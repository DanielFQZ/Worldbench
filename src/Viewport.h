#pragma once
#include "Editor.h"
#include "ViewportBindings.h"
#include <QAbstractNativeEventFilter>
#include <QElapsedTimer>
#include <QMatrix4x4>
#include <QLine>
#include <QProperty>
#include <QQuickRhiItem>
#include <QSet>
#include <QTimer>
#include <deque>
#include <optional>

namespace wb { struct MapOverlayMesh; }

struct RenderMetrics {
    // 0 Qt, 1 loading, 2 Wicked, 3 Wicked DXR, 4 Qt fallback,
    // 5 Wicked without requested DXR, 6 temporary Qt, 7 distant view, 8 no active ray effect,
    // 9/10/11 complete Qt fallback due to geometry, texture or draw limits.
    std::atomic<int> rendererStatus{0};
    std::atomic<int> sharedLimit{0};
    std::atomic<uint64_t> sharedGeometryBudgetBytes{0}, sharedTextureBudgetBytes{0},
        localBudgetBytes{0}, localUsageBytes{0}, sharedEffectMeshes{0}, sharedDrawnEffects{0};
    std::atomic_uint64_t renderedSourceRevision{0}, renderedMeshRevision{0}, previewSourceRevision{0};
    std::atomic_int previewCopies{0}, blurFrames{0}, giFrames{0};
    std::atomic<uint64_t> sharedCopies{0}, sharedUploads{0}, sharedReuses{0}, sharedBusy{0}, sharedSkipped{0};
    std::atomic<uint64_t> sharedComplete{0}, sharedPresented{0}, sharedPending{0}, sharedFrameDropped{0},
        sharedVisible{0}, sharedDrawn{0}, sharedTextureBytes{0}, sharedResidentBytes{0}, sharedUploadBytes{0},
        sharedDrawCalls{0}, sharedAlpha{0}, sharedWater{0}, sharedSky{0}, sharedShadow{0}, sharedReflections{0},
        sharedInstances{0}, sharedToken{0}, sharedOutputToken{0}, sharedRecycled{0}, sharedSpareBytes{0};
    std::atomic<uint64_t> rayFrames{0}, rayDraws{0}, rayInstances{0}, rayTriangles{0}, rayBytes{0},
        rayPending{0}, raySkipped{0}, rayBuilt{0}, rayReused{0};
    std::atomic_bool sharedActive{false}, sharedWicked{false}, sharedRayCapable{false};
    std::atomic_int rayWaitMicros{0}, submitMicros{0}, uploadKiB{0}, residentKiB{0}, draws{0};
    std::atomic_int detailMicros{0}, pickMicros{0}, iconMicros{0}, iconTerrainSkips{0};
    std::atomic_int effectKiB{0}, shadowUpdates{0}, farShadowUpdates{0}, reflectionUpdates{0};
    std::atomic_int gpuMicros{0}, pixelWidth{0}, pixelHeight{0}, objectTriangles{0}, objectLods{0},
        objectBatches{0};
    std::atomic_bool visibleWater{false}, seaPreview{false};
    std::atomic<float> seaSurface{0};
    std::atomic_bool uploadPending{false}, uploadFailed{false};
    std::atomic_uint uploadRetry{0};
    std::atomic_uint64_t gpuBudgetBytes{0}, uploadPeakBytes{0};
};

class Viewport : public QQuickRhiItem, public QAbstractNativeEventFilter {
    Q_OBJECT
    Q_PROPERTY(StructureEditor *builder READ builder WRITE setBuilder NOTIFY editorChanged)
    Q_PROPERTY(QVariantList builderOverlay READ builderOverlay NOTIFY cameraChanged)
    Q_PROPERTY(Editor *editor READ editor WRITE setEditor NOTIFY editorChanged)
    Q_PROPERTY(QString renderText READ renderText NOTIFY metricsChanged)
    Q_PROPERTY(int rendererMode READ rendererMode WRITE setRendererMode NOTIFY rendererModeChanged)
    Q_PROPERTY(int rendererStatus READ rendererStatus NOTIFY rendererStatusChanged)
    Q_PROPERTY(bool uploadFailed READ uploadFailed NOTIFY metricsChanged)
    Q_PROPERTY(QString cameraText READ cameraText NOTIFY cameraChanged)
    Q_PROPERTY(QString hitText READ hitText NOTIFY cameraChanged)
    Q_PROPERTY(Viewport *navigationSource READ navigationSource WRITE setNavigationSource NOTIFY navigationSourceChanged)
    Q_PROPERTY(bool rawInput READ rawInput WRITE setRawInput NOTIFY navigationSettingsChanged)
    Q_PROPERTY(bool rawActive READ rawActive NOTIFY cameraChanged)
    Q_PROPERTY(double sensitivity READ sensitivity WRITE setSensitivity NOTIFY navigationSettingsChanged)
    Q_PROPERTY(bool flightInertia READ flightInertia WRITE setFlightInertia NOTIFY navigationSettingsChanged)
    Q_PROPERTY(QVariantList creationOverlay READ creationOverlay NOTIFY cameraChanged)
    Q_PROPERTY(QVariantMap gizmoOverlay READ gizmoOverlay NOTIFY cameraChanged)
    Q_PROPERTY(int gizmoMode READ gizmoMode WRITE setGizmoMode NOTIFY cameraChanged)
    Q_PROPERTY(bool snapEnabled READ snapEnabled WRITE setSnapEnabled NOTIFY cameraChanged)
    Q_PROPERTY(int rawPackets READ rawPackets NOTIFY cameraChanged)
    Q_PROPERTY(int textureAnisotropy READ textureAnisotropy WRITE setTextureAnisotropy NOTIFY cameraChanged)
    Q_PROPERTY(bool showInstanceBounds READ showInstanceBounds WRITE setShowInstanceBounds NOTIFY showInstanceBoundsChanged)
    Q_PROPERTY(bool showInstanceIcons READ showInstanceIcons WRITE setShowInstanceIcons NOTIFY cameraChanged)
    Q_PROPERTY(int instanceIconOptions READ instanceIconOptions WRITE setInstanceIconOptions NOTIFY instanceIconOptionsChanged)
    Q_PROPERTY(int iconRevision READ iconRevision NOTIFY iconProjectionChanged)
    Q_PROPERTY(bool transparentWater READ transparentWater WRITE setTransparentWater NOTIFY transparentWaterChanged)
    Q_PROPERTY(bool blockGrid READ blockGrid WRITE setBlockGrid NOTIFY cameraChanged)
    Q_PROPERTY(bool antialiasing READ antialiasing WRITE setAntialiasing NOTIFY cameraChanged)
    Q_PROPERTY(bool navigationScale READ navigationScale WRITE setNavigationScale NOTIFY cameraChanged)
    Q_PROPERTY(bool motionBlur READ motionBlur WRITE setMotionBlur NOTIFY cameraChanged)
    Q_PROPERTY(bool screenGI READ screenGI WRITE setScreenGI NOTIFY cameraChanged)
    Q_PROPERTY(int motionBlurStrength READ motionBlurStrength WRITE setMotionBlurStrength NOTIFY cameraChanged)
    Q_PROPERTY(int renderScale READ renderScale WRITE setRenderScale NOTIFY cameraChanged)
    Q_PROPERTY(int shadowQuality READ shadowQuality WRITE setShadowQuality NOTIFY cameraChanged)
  public:
    Q_PROPERTY(QVariantMap builderControlGizmo READ builderControlGizmo NOTIFY cameraChanged)
    Q_PROPERTY(bool buildingPreviewBusy READ buildingPreviewBusy NOTIFY cameraChanged)
    StructureEditor *builder() const { return m_builder; }
    void setBuilder(StructureEditor *builder);
    QVariantList builderOverlay() const { return builderOverlayGeometry(nullptr,nullptr); }
    QVariantList builderOverlayGeometry(std::vector<wb::Vertex> *lines, std::vector<wb::Vertex> *fills) const;
    std::vector<wb::Vertex> builderGroundVertices() const;
    QVariantMap builderControlGizmo() const;
    bool holdingBuilding() const {
        return m_buildingCommit && m_metrics->renderedSourceRevision.load() < m_buildingCommit;
    }
    wb::MeshPtr buildingMesh() const {
        return m_buildingMesh || !holdingBuilding() ? m_buildingMesh : m_buildingHold;
    }
    uint64_t buildingCommit() const { return m_buildingMesh ? 0 : m_buildingCommit; }
    const std::vector<wb::MeshPtr> &buildingTiles() const {
        return m_buildingMesh || !holdingBuilding() ? m_buildingTiles : m_buildingHoldTiles;
    }
    bool additivePreview() const {
        return m_buildingMesh ? m_additivePreview : holdingBuilding() && m_additiveHold;
    }
    wb::MeshPtr builderSelectionMesh() const { return m_builderSelectionMesh; }
    QMatrix4x4 builderSelectionMatrix() const { return m_builderSelectionMatrix; }
    bool builderSelectionBusy() const {
        return m_builderSelectionWatcher.isRunning() || m_builderSelectionPending;
    }
    QMatrix4x4 buildingMatrix() const {
        return m_buildingMesh || !holdingBuilding() ? m_buildingMatrix : m_buildingHoldMatrix;
    }
    bool buildingPreviewBusy() const { return m_buildingWatcher.isRunning() || m_buildingPending; }
    Q_INVOKABLE void clearBuilderSelection();
    Q_INVOKABLE void builderView(const QString &view);
    Q_INVOKABLE bool dropShape(QString type, QPointF point, bool commit = false);
    explicit Viewport(QQuickItem *parent = nullptr);
    ~Viewport() override;
    Viewport *navigationSource() const { return m_navigationSource; }
    void setNavigationSource(Viewport *source);
    bool rawInput() const { return navigation().m_rawInput; }
    bool rawActive() const { return m_rawActive; }
    int rawPackets() const { return m_rawPackets; }
    int textureAnisotropy() const { return m_textureAnisotropy; }
    void setTextureAnisotropy(int value);
    bool showInstanceBounds() const { return m_showInstanceBounds; }
    void setShowInstanceBounds(bool enabled);
    bool showInstanceIcons() const { return m_showInstanceIcons; }
    void setShowInstanceIcons(bool enabled);
    // Persist these independent visibility flags by value, not by menu order.
    enum IconOption {
        TerrainIcons = 1, VolumeIcons = 2, StructureIcons = 4, RoadIcons = 8,
        WaterIcons = 16, LavaIcons = 32, SeaExclusionIcons = 64,
        PortIcons = 128, NetworkLinks = 256, CompactIcons = 512, SelectedIconsOnly = 1024,
        DefaultIcons = TerrainIcons | VolumeIcons | StructureIcons | RoadIcons | WaterIcons |
                       LavaIcons | SeaExclusionIcons | PortIcons | NetworkLinks | CompactIcons
    };
    Q_ENUM(IconOption)
    int instanceIconOptions() const { return m_instanceIconOptions; }
    void setInstanceIconOptions(int flags);
    int iconRevision() const { return m_iconRevision; }
    bool transparentWater() const { return m_transparentWater; }
    void setTransparentWater(bool enabled);
    bool blockGrid() const { return m_blockGrid; }
    void setBlockGrid(bool enabled);
    bool antialiasing() const { return sampleCount() > 1; }
    void setAntialiasing(bool enabled);
    bool navigationScale() const { return m_navigationScale; }
    bool motionBlur() const { return m_motionBlur; }
    void setNavigationScale(bool);
    void setMotionBlur(bool);
    bool screenGI() const { return m_screenGI; }
    void setScreenGI(bool);
    QMatrix4x4 previousProjection() const { return m_previousProjection; }
    QVector3D cameraDelta() const { return m_cameraDelta; }
    bool navigatingEffects() const { return m_restoreEffects.isActive(); }
    bool navigatingRays() const { return m_rendererMode == 2 && navigatingEffects(); }
    float shutterFraction() const { return m_shutterFraction; }
    int motionBlurStrength() const { return m_motionBlurStrength; }
    void setMotionBlurStrength(int value);
    int renderScale() const { return m_renderScale; }
    int shadowQuality() const { return m_shadowQuality; }
    void setRenderScale(int value);
    void setShadowQuality(int value);
    Q_INVOKABLE bool dropRoad(const QString &from, QPointF point);
    QVector3D roadAnchor(const wb::RoadNode &node) const;
    Q_INVOKABLE bool dropWater(bool lake,double x,double y,bool excludeSea=false);
    Q_INVOKABLE void previewAsset(const QString &id, double x, double y);
    Q_INVOKABLE void clearAssetPreview();
    wb::MeshPtr selectionProxy() const { return m_selectionProxy; }
    void refreshSelectionProxy();
    uint64_t ghostCommit() const { return m_ghostUntilRevision; }
    wb::MeshPtr ghostMesh() const {
        return m_ghostVisible && (!m_ghostUntilRevision ||
               m_metrics->renderedSourceRevision.load() < m_ghostUntilRevision) ? m_ghostMesh : wb::MeshPtr{};
    }
    QMatrix4x4 ghostBoundsPose() const { return m_ghostBoundsPose; }
    const std::vector<QPointF> &ghostPolygon() const { return m_ghostPolygon; }
    bool hasGhostBounds() const { return m_ghostVolume && (!m_ghostVisible || !m_ghostMesh); }
    QVector3D ghostMin() const { return m_ghostMin; }
    QVector3D ghostMax() const { return m_ghostMax; }
    QMatrix4x4 ghostTransform() const { return m_ghostTransform; }
    double sensitivity() const { return navigation().m_sensitivity; }
    void setRawInput(bool value);
    void setSensitivity(double value);
    bool flightInertia() const { return navigation().m_flightInertia; }
    void setFlightInertia(bool value);
    bool nativeEventFilter(const QByteArray &type, void *message, qintptr *result) override;
    void applyCamera(const QJsonObject &arguments);
    QJsonObject cameraState() const;
    QVariantMap gizmoOverlay() const;
    Q_INVOKABLE bool overGizmo(QPointF p) const { return hitGizmo(p,gizmoHandles())>=0; }
    QVariantList creationOverlay() const;
    size_t denseTargetCount() const { return m_denseTargets.size(); }
    Q_INVOKABLE QVariantList markerSnapshot() const { return creationOverlay(); }
    Q_INVOKABLE QVariantList markerDelegates() const {
        return projectMarkers() ? m_delegateMarkers : QVariantList{};
    }
    // Invokable return values are snapshots. QML list-property indexing can
    // otherwise re-enter a C++ property reader once per element.
    Q_INVOKABLE QVariantMap gizmoSnapshot() const { return gizmoHandles(); }
    Q_INVOKABLE QVariantMap volumePolygonOverlay() const;
    const wb::PcgVolume &volumeForDisplay(const wb::PcgVolume &stored) const;
    Q_INVOKABLE QVariantMap networkSnapshot() const;
    Q_PROPERTY(QVariantList waterfallHandles READ waterfallHandles NOTIFY cameraChanged)
    QVariantList waterfallHandles() const;
    Q_PROPERTY(QVariantMap riverLines READ riverLines NOTIFY cameraChanged)
    QVariantMap riverLines() const;
    Q_INVOKABLE bool dropAsset(const QString &id, double x, double y);
    int gizmoMode() const;
    bool auxiliaryGizmo() const;
    Q_INVOKABLE void setGizmoMode(int mode);
    bool gizmoDragging() const { return m_gizmoDragging; }
    QVector3D duplicateOffset() const { return m_duplicateDrag ? m_duplicateDelta : QVector3D{}; }
    QVector3D groupMoveOffset() const { return m_groupMove ? m_duplicateDelta : QVector3D{}; }
    bool snapEnabled() const { return m_snapEnabled; }
    void setSnapEnabled(bool enabled);
    Editor *editor() const { return m_editor; }
    void setEditor(Editor *editor);
    QString cameraText() const;
    QString hitText() const;
    Q_INVOKABLE void resetCamera();
    Q_INVOKABLE void retryTerrainUpload() {
        ++m_metrics->uploadRetry;
        update();
    }
    Q_INVOKABLE void frameWorld();
    Q_INVOKABLE QVariantMap partitionCamera() const;
    Q_INVOKABLE QVariantMap mapMarkerDrag(QPointF start, QPointF current, int x, int z, int iconHeight) const;
    Q_INVOKABLE QVariantMap mapMarkerPoint(QPointF point, bool allowGap) const;
    Q_INVOKABLE double mapMarkerHeight(int x, int z, bool spawn) const;
    Q_INVOKABLE QVariantList mapMarkerPath(const QVariantList &corners, bool closed, int budget) const;
    Q_INVOKABLE void setMapOverlayDraft(const QVariantMap &draft, bool closed);
    Q_INVOKABLE bool mapOverlayVisible(QVector3D target) const;
    Q_INVOKABLE QVariantList mapOverlayLabels() const;
    Q_INVOKABLE QVariantMap mapOverlayControls() const;
    Q_INVOKABLE QString mapOverlayAt(QPointF screen) const;
    std::shared_ptr<const wb::MapOverlayMesh> mapOverlayMesh(bool draft) const;
    Q_INVOKABLE void framePartitions();
    Q_INVOKABLE void movePartitionCamera(QPointF from, QPointF to, double zoom);
    Q_INVOKABLE bool handlesNavigation(int buttons, int modifiers) const;
    QString renderText() const;
    int rendererMode() const { return m_rendererMode; }
    void setRendererMode(int mode);
    int rendererStatus() const { return m_rendererStatus; }
    bool uploadFailed() const { return m_metrics->uploadFailed.load(); }
    std::shared_ptr<RenderMetrics> renderMetrics() const { return m_metrics; }
    Q_INVOKABLE void focusTarget();
    Q_INVOKABLE void jumpTo(int x, int z);
    QMatrix4x4 viewProjection() const;
    QMatrix4x4 skyRays() const;
    QVector3D camera() const { return m_camera; }
    QVector3D orbitPivot() const { return m_pivot; }
    wb::Hit hit() const { return m_hit; }
    std::shared_ptr<std::atomic_int> frameCounter() const { return m_frames; }
  signals:
    void rendererModeChanged();
    void rendererStatusChanged();
    void metricsChanged();
    void editorChanged();
    void transparentWaterChanged();
    void showInstanceBoundsChanged();
    void instanceIconOptionsChanged();
    void iconProjectionChanged();
    void volumePreviewChanged();
    void cameraChanged();
    void instanceMenuRequested(QString id, QPointF position);
    void navigationSourceChanged();
    void navigationSettingsChanged();
    void navigationBindingsChanged();

  protected:
    QQuickRhiItemRenderer *createRenderer() override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void hoverMoveEvent(QHoverEvent *) override;
    void hoverLeaveEvent(QHoverEvent *) override;
    bool event(QEvent *event) override;
    void keyPressEvent(QKeyEvent *) override;
    void keyReleaseEvent(QKeyEvent *) override;
    void focusOutEvent(QFocusEvent *) override;
    void mouseUngrabEvent() override;

  private:
    friend class IconNavigationTests;
    QPointer<StructureEditor> m_builder;
    mutable uint64_t m_builderCacheRevision = ~uint64_t(0);
    mutable QMap<QString, std::vector<std::array<QVector3D, 4>>> m_builderMasks;
    mutable wb::SharedValues<wb::StructureBlock> m_builderSolidSource;
    mutable std::set<std::tuple<int, int, int>> m_builderSolid;
    QVector3D builderPoint(QPointF p, bool add, bool plane = false, QVector3D *normal = nullptr) const;
    std::pair<QVector3D, QVector3D> builderGround() const;
    bool builderPress(QMouseEvent *event);
    QVariantList m_sculptPath;
    QVector3D m_sculptNormal, m_sculptAnchor, m_sculptDrag;
    QPointF m_sculptStart;
    QElapsedTimer m_sculptClock;
    qint64 m_sculptPulse = -1;
    static constexpr int SculptInterval = 80;
    QPointF m_sculptPointer;
    QVector3D m_sculptMoveBase;
    bool m_sculptInverse = false;
    QVector3D brushNormal() const;
    QString m_strokeMode;
    void sampleSculpt(QPointF point);
    void finishSculpt(bool cancel);
    uint64_t m_builderBoxRevision = 0;
    bool m_builderPointerInside = false;
    QTimer m_builderRightTimer;
    QElapsedTimer m_builderRightElapsed;
    bool m_builderRightPending = false;
    QPointF m_builderRightStart, m_builderRightGlobal;
    QString m_builderRightAsset;
    Qt::MouseButton m_builderDrawButton = Qt::NoButton;
    void beginBuilderNavigation();
    bool builderClick(QPointF point, Qt::MouseButton button, Qt::KeyboardModifiers modifiers);
    bool m_builderBox = false, m_builderVolumeBox = false, m_builderBoxAppend = false;
    bool m_builderHoverValid = false, m_builderEraseValid = false;
    bool m_builderFaceValid = false, m_builderHeightStage = false, m_builderHandleDrag = false,
         m_builderHandleShape = false;
    QVector3D m_builderFaceNormal;
    QPointF m_builderHeightAnchor, m_builderHandleStart;
    QString m_builderHandleId;
    int m_builderHandleAxis = -1, m_builderHandleCorner = 0;
    QStringList m_builderControlKeys;
    QVariantMap activeBuilderControl(const QVariantList &handles) const;
    struct BuildingPreviewResult {
        wb::MeshPtr mesh;
        QMatrix4x4 matrix;
        std::vector<wb::MeshPtr> tiles;
        uint64_t request = 0, session = 0;
        QString error;
    };
    QFutureWatcher<BuildingPreviewResult> m_builderSelectionWatcher;
    wb::MeshPtr m_builderSelectionMesh;
    QMatrix4x4 m_builderSelectionMatrix;
    uint64_t m_builderSelectionRequest = 0, m_builderSelectionRevision = ~uint64_t(0);
    bool m_builderSelectionPending = false;
    void requestBuilderSelection();
    void launchBuilderSelection();
    QFutureWatcher<BuildingPreviewResult> m_buildingWatcher;
    QTimer m_buildingTimer;
    bool m_additivePreview = false, m_additiveHold = false;
    wb::MeshPtr m_buildingMesh;
    QMatrix4x4 m_buildingMatrix;
    uint64_t m_buildingRequest = 0, m_buildingSession = 0;
    wb::MeshPtr m_buildingHold;
    std::shared_ptr<wb::SculptMeshCache> m_sculptCache;
    std::vector<wb::MeshPtr> m_buildingTiles, m_buildingHoldTiles;
    QMatrix4x4 m_buildingHoldMatrix;
    uint64_t m_buildingCommit = 0;
    QVector3D m_buildingOffset;
    bool m_transformPreview = false;
    void clearBuildingHold();
    void holdBuildingPreview(uint64_t revision);
    bool m_buildingPending = false;
    std::optional<wb::StructurePart> m_buildingRecipe;
    std::optional<wb::StructurePart> m_dropShape;
    QString m_dropAsset;
    uint64_t m_buildingRevision = 0;
    void requestBuildingPreview();
    void launchBuildingPreview();
    void initializeBuildingPreview();
    QString m_builderOffsetAssetId;
    QVariantMap m_builderControl;
    int m_builderMoveAxis = 0;
    QVector3D m_builderHandleAnchor, m_builderLastOffset;
    std::optional<wb::StructurePart> m_builderHandlePart;
    wb::StructurePart m_builderOriginalPart;
    std::vector<QVector3D> m_builderOriginalVertices;
    QVector3D m_builderHandleLo, m_builderHandleHi, m_builderHandlePreviewLo, m_builderHandlePreviewHi;
    QVariantList builderHandles() const;
    bool pressBuilderHandle(QPointF point, bool extend);
    void moveBuilderHandle(QPointF point, bool proportional);
    void finishBuilderHandle(bool cancel = false);
    void updateBuilderHeight(QPointF point);
    QString pickBuilderBox(QPointF point) const;
    QVector3D m_builderHoverCell, m_builderEraseCell, m_builderBoxFrom, m_builderBoxTo;
    void updateBuilderHover(QPointF position);
    QVector3D builderBoxPoint(QPointF position) const;
    QPointF m_builderBoxStart, m_builderBoxEnd;
    void finishBuilderBox(bool cancel = false);
    int m_textureAnisotropy = 8;
    bool m_transparentWater = false;
    bool m_blockGrid = false, m_showInstanceIcons = true, m_showInstanceBounds = true;
    int m_instanceIconOptions = DefaultIcons;
    int m_iconRevision = 0;
    QSizeF m_iconSize;
    QMatrix4x4 m_iconMatrix;
    bool m_iconGhost = false, m_iconDragging = false;
    mutable bool m_iconsDirty = true;
    struct OcclusionCell {
        int column=-1;
        int16_t height=0, top=0, lastY=0;
        bool sparse=false, blocked=false;
    };
    mutable std::vector<OcclusionCell> m_iconHeights;
    mutable std::vector<int16_t> m_iconTerrainCeilings;
    mutable uint64_t m_ceilingRevision = ~uint64_t(0);
    mutable std::weak_ptr<const wb::GeneratedCreation> m_ceilingGeneration;
    // First unoccupied Y above every authored block, structure and paint layer in a chunk.
    mutable std::vector<int16_t> m_iconObjectCeilings;
    std::weak_ptr<const wb::MeshScene> m_invalidIconScene;
    int iconObjectCeiling(const wb::World &world, int page) const;
    void cacheIconTerrainCeilings(const wb::World &world) const;
    mutable uint64_t m_iconWorldRevision=~uint64_t(0);
    mutable std::weak_ptr<const wb::GeneratedCreation> m_iconGeneration;
    mutable QHash<int, double> m_mapMarkerHeights;
    void invalidateMapOverlay();
    void checkMapSurface() const;
    mutable std::vector<OcclusionCell> m_mapOcclusion;
    struct OverlaySight {
        QVector3D target, eye;
        bool valid=false, visible=false;
    };
    mutable std::vector<OverlaySight> m_mapSight;
    bool traceMapOverlay(QVector3D target) const;
    struct MapControl {
        QVector3D anchor;
        int index;
        bool insert;
        QPoint point;
    };
    mutable std::vector<MapControl> m_mapControls;
    mutable std::shared_ptr<const wb::MapOverlayMesh> m_savedOverlay, m_draftOverlay;
    QJsonObject m_overlayDraft;
    bool m_overlayClosed=false;
    mutable uint64_t m_mapMarkerRevision = ~uint64_t(0);
    mutable std::weak_ptr<const wb::GeneratedCreation> m_mapMarkerGeneration;
    struct MarkerAnchor {
        QString id, name;
        const char *kind;
        QString glyph;
        QVector3D position;
        int priority;
        bool enabled, terrain;
        mutable bool occluded = false, detailed = false;
        mutable QVector3D testedFrom{}, blocker{};
        mutable float sightY=0;
        mutable uint64_t testedRevision=~uint64_t(0);
    };
    struct MarkerGroup {
        QVector3D center;
        float radius = 0;
        std::vector<MarkerAnchor> items;
    };
    // Camera-independent data. Groups preserve object order in small scenes.
    mutable std::vector<MarkerGroup> m_markerGroups;
    mutable bool m_anchorsDirty = true;
    void rebuildMarkerGroups() const;
    struct GizmoIndices {
        int terrain = -2, volume = -2, preset = -2, water = -2, road = -2;
    };
    mutable GizmoIndices m_gizmoIndices;
    // Anchors belong to m_markerGroups and live until the next projection.
    struct ProjectedMarker {
        const MarkerAnchor *anchor;
        QPointF pos;
        float distance, scale;
        QVariantMap snapshot() const;
    };
    mutable std::vector<ProjectedMarker> m_projectedMarkers;
    bool projectMarkers() const;
    mutable QVariantList m_visibleMarkers, m_delegateMarkers;
    QQuickItem *m_badgeLayer = nullptr;
    QQuickItem *m_dotLayer = nullptr;
    struct DenseTarget { QPointF pos; QString id; float radius; };
    mutable std::vector<DenseTarget> m_denseTargets;
    static QVector3D gizmoAnchor(const wb::TerrainInstance &i);
    QVector3D m_iconGroupOffset;
    void refreshIcons(bool force = false);
    int m_renderScale = 100, m_shadowQuality = 2;
    int m_rendererMode = 0, m_rendererStatus = 0;
    QPropertyNotifier m_rendererModeNotifier;
    bool m_screenGI=true,m_navigationScale=true,m_motionBlur=false,m_reducePixels=false;
    QTimer m_restorePixels,m_endBlur,m_recenterDetail,m_restoreEffects;
    QPoint m_detailCenter;
    uint64_t m_centerRevision=~uint64_t(0);
    QElapsedTimer m_lastMotion;
    // Translation-free matrices keep sub-block motion precise on large maps.
    QMatrix4x4 m_previousProjection, m_lastProjection;
    QVector3D m_cameraDelta, m_lastCamera, m_lastForward;
    QSizeF m_lastViewport;
    float m_shutterFraction=0;
    int m_motionBlurStrength=100;
    void noteMotion();
    void updateRenderSize();
    QString m_ghostId, m_ghostName, m_ghostGlyph;
    QFutureWatcher<wb::MeshPtr> m_proxyWatcher;
    wb::MeshPtr m_selectionProxy;
    const void *m_proxyBlocks = nullptr;
    std::shared_ptr<const wb::AssetLibrary> m_proxyLibrary;
    wb::MeshPtr m_ghostMesh;
    QMatrix4x4 m_ghostTransform, m_ghostBoundsPose;
    std::vector<QPointF> m_ghostPolygon;
    bool m_ghostVisible = false;
    bool m_ghostVolume = false;
    QVector3D m_ghostMin, m_ghostMax;
    uint64_t m_ghostUntilRevision = 0;
    uint64_t m_ghostSourceRevision = 0;
    QFutureWatcher<wb::MeshPtr> m_ghostWatcher;
    QPointF projectPoint(QVector3D p, bool *visible = nullptr) const;
    bool pressGizmo(QPointF p, bool duplicate = false);
    void moveGizmo(QPointF p);
    void finishGizmo(bool cancel = false);
    int hitGizmo(QPointF p, const QVariantMap &overlay) const;
    bool rotationVector(QPointF p, QVector3D &vector) const;
    QVector3D gizmoScaleSigns(const QString &id) const;
    bool creationGizmo(wb::TerrainInstance &transform, QVector3D &anchor, QString &kind) const;
    int m_gizmoMode = 0, m_gizmoAxis = -1, m_gizmoHover = -1;
    QString m_auxiliaryTool;
    bool m_gizmoDragging = false;
    bool m_duplicateDrag = false, m_duplicatePrepared = false;
    bool m_groupMove = false, m_instanceMenuPending = false;
    QPointF m_instanceMenuStart;
    float m_instanceMenuTravel = 0;
    QVariantMap gizmoHandles() const;
    QString instanceBadgeAt(QPointF point) const;
    QVector3D m_duplicateDelta;
    QPointF m_gizmoStart, m_gizmoScreenCenter, m_gizmoScreenAxis;
    QPointF m_gizmoPlaneU, m_gizmoPlaneV, m_gizmoLast;
    QVector3D m_gizmoCenter;
    QVector3D m_rotationStart, m_rotationLast;
    bool m_rotationRay = false, m_snapEnabled = false;
    QString m_gizmoReadout;
    double m_gizmoAngle = 0;
    double m_gizmoWorldLength = 1;
    wb::TerrainInstance m_gizmoInitial;
    QString m_gizmoKind;
    int m_planeDelta = 0;
    // Horizontal union of loaded partitions, independent of plane height and camera.
    struct PlaneBoundary {
        QRect bounds;
        std::weak_ptr<const wb::WorldPartitions> layout;
        std::vector<QLine> edges;
        std::vector<QPoint> corners;
        void rebuild(const wb::World &w);
    };
    mutable PlaneBoundary m_planeBoundary;
    QVector3D m_gizmoVolumeSize;
    struct VolumeEdit {
        enum Kind { Vertex, Insert, Remove, Lower, Upper } kind = Vertex;
        wb::PcgVolume original, preview;
        int index = -1;
        uint64_t revision = 0;
        QPointF start;
        QVector3D anchor;
        bool valid = true;
    };
    std::optional<VolumeEdit> m_volumeEdit;
    const wb::PcgVolume *editableVolume() const;
    bool beginVolumeEdit(QPointF position, bool remove);
    void moveVolumeEdit(QPointF position);
    void finishVolumeEdit(bool cancel);
    QVector3D forward() const;
    QVector3D right() const;
    QString pickCreation(QPointF position) const;
    void pick(QPointF pos);
    void paintTo(const wb::Hit &hit, bool endpoint = false);
    void drainPaint(bool all = false);
    std::deque<std::pair<wb::Hit, bool>> m_paintQueue;
    bool m_releasePending = false, m_drainingPaint = false;
    wb::Hit m_strokeAnchor;
    double m_strokeTravel = 0;
    void stopInput();
    void tick();
    void advanceNavigation();
    QMetaObject::Connection m_navigationFrame;
    void changedCamera();
    void updatePreviewDetail();
    uint64_t m_detailRevision = ~uint64_t(0);
    void navigate(float dx, float dy);
    void beginRawInput();
    void endRawInput();
    Editor *m_editor = nullptr;
    QVector3D m_camera{80, 65, 100}, m_pivot{0, 20, 0};
    QString m_focusedPlacement;
    QVector3D m_velocity;
    // Asset viewports share input preferences, while keeping camera and gesture state local.
    QPointer<Viewport> m_navigationSource;
    const Viewport &navigation() const { return m_navigationSource ? *m_navigationSource : *this; }
    bool m_flightInertia = true;
    float m_yaw = -38.66f, m_pitch = -19.36f, m_speed = 35;
    QPointF m_pointer, m_anchorGlobal;
    wb::Hit m_hit;
    QTimer m_timer, m_metricsTimer, m_orbitSettle;
    bool m_orbitFramePending=false;
    QElapsedTimer m_toolCycleClock;
    bool m_toolCycleActive = false;
    int m_toolCycleLast = -1;
    std::shared_ptr<RenderMetrics> m_metrics = std::make_shared<RenderMetrics>();
    QElapsedTimer m_elapsed, m_stampClock;
    QSet<int> m_keys;
    using Gesture = viewportInput::Gesture;
    Gesture m_gesture = Gesture::None, m_builderRightGesture = Gesture::None;
    QHash<QString, Gesture> m_mouseBindings;
    std::array<int, viewportInput::FlightCount> m_flightKeys{};
    Qt::KeyboardModifiers m_navigationModifiers;
    void refreshNavigationBindings();
    Gesture navigationGesture(Qt::MouseButtons buttons, Qt::KeyboardModifiers modifiers) const;
    void updateNavigationModifiers(Qt::KeyboardModifiers modifiers);
    bool flightKeyEvent(const QKeyEvent *event) const;
    void startNavigation(Gesture gesture, QPointF global, Qt::KeyboardModifiers modifiers);
    Qt::MouseButtons m_buttons;
    bool m_sculpting = false, m_reverse = false;
    bool m_selecting = false;
    QPoint m_selectionStart;
    bool m_rawInput = true, m_rawActive = false;
    double m_sensitivity = .12;
    int m_rawPackets = 0;
    std::shared_ptr<std::atomic_int> m_frames = std::make_shared<std::atomic_int>(0);
};
