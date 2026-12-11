#pragma once
#include "Editor.h"
#include <QAbstractNativeEventFilter>
#include <QElapsedTimer>
#include <QMatrix4x4>
#include <QQuickRhiItem>
#include <QSet>
#include <QTimer>
#include <deque>

struct RenderMetrics {
    std::atomic_uint64_t renderedSourceRevision{0}, renderedMeshRevision{0};
    std::atomic_int submitMicros{0}, uploadKiB{0}, residentKiB{0}, draws{0};
    std::atomic_int effectKiB{0}, shadowUpdates{0}, reflectionUpdates{0};
    std::atomic_int gpuMicros{0}, pixelWidth{0}, pixelHeight{0}, objectTriangles{0}, objectLods{0},
        objectBatches{0};
    std::atomic_bool visibleWater{false}, seaPreview{false};
    std::atomic_int seaSurface{0};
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
    Q_PROPERTY(bool uploadFailed READ uploadFailed NOTIFY metricsChanged)
    Q_PROPERTY(QString cameraText READ cameraText NOTIFY cameraChanged)
    Q_PROPERTY(QString hitText READ hitText NOTIFY cameraChanged)
    Q_PROPERTY(bool rawInput READ rawInput WRITE setRawInput NOTIFY cameraChanged)
    Q_PROPERTY(bool rawActive READ rawActive NOTIFY cameraChanged)
    Q_PROPERTY(double sensitivity READ sensitivity WRITE setSensitivity NOTIFY cameraChanged)
    Q_PROPERTY(bool flightInertia READ flightInertia WRITE setFlightInertia NOTIFY cameraChanged)
    Q_PROPERTY(QVariantList creationOverlay READ creationOverlay NOTIFY cameraChanged)
    Q_PROPERTY(QVariantMap gizmoOverlay READ gizmoOverlay NOTIFY cameraChanged)
    Q_PROPERTY(int gizmoMode READ gizmoMode WRITE setGizmoMode NOTIFY cameraChanged)
    Q_PROPERTY(bool snapEnabled READ snapEnabled WRITE setSnapEnabled NOTIFY cameraChanged)
    Q_PROPERTY(int rawPackets READ rawPackets NOTIFY cameraChanged)
    Q_PROPERTY(int textureAnisotropy READ textureAnisotropy WRITE setTextureAnisotropy NOTIFY cameraChanged)
    Q_PROPERTY(bool showInstanceIcons READ showInstanceIcons WRITE setShowInstanceIcons NOTIFY cameraChanged)
    Q_PROPERTY(bool blockGrid READ blockGrid WRITE setBlockGrid NOTIFY cameraChanged)
    Q_PROPERTY(bool antialiasing READ antialiasing WRITE setAntialiasing NOTIFY cameraChanged)
    Q_PROPERTY(int renderScale READ renderScale WRITE setRenderScale NOTIFY cameraChanged)
    Q_PROPERTY(int shadowQuality READ shadowQuality WRITE setShadowQuality NOTIFY cameraChanged)
  public:
    Q_PROPERTY(QVariantMap builderControlGizmo READ builderControlGizmo NOTIFY cameraChanged)
    Q_PROPERTY(bool buildingPreviewBusy READ buildingPreviewBusy NOTIFY cameraChanged)
    StructureEditor *builder() const { return m_builder; }
    void setBuilder(StructureEditor *builder);
    QVariantList builderOverlay() const;
    std::vector<wb::Vertex> builderGroundVertices() const;
    QVariantMap builderControlGizmo() const;
    wb::MeshPtr buildingMesh() const { return m_buildingMesh; }
    wb::MeshPtr builderSelectionMesh() const { return m_builderSelectionMesh; }
    QMatrix4x4 builderSelectionMatrix() const { return m_builderSelectionMatrix; }
    bool builderSelectionBusy() const {
        return m_builderSelectionWatcher.isRunning() || m_builderSelectionPending;
    }
    QMatrix4x4 buildingMatrix() const { return m_buildingMatrix; }
    bool buildingPreviewBusy() const { return m_buildingWatcher.isRunning() || m_buildingPending; }
    Q_INVOKABLE void clearBuilderSelection();
    Q_INVOKABLE void builderView(const QString &view);
    explicit Viewport(QQuickItem *parent = nullptr);
    ~Viewport() override;
    bool rawInput() const { return m_rawInput; }
    bool rawActive() const { return m_rawActive; }
    int rawPackets() const { return m_rawPackets; }
    int textureAnisotropy() const { return m_textureAnisotropy; }
    void setTextureAnisotropy(int value);
    bool showInstanceIcons() const { return m_showInstanceIcons; }
    void setShowInstanceIcons(bool enabled);
    bool blockGrid() const { return m_blockGrid; }
    void setBlockGrid(bool enabled);
    bool antialiasing() const { return sampleCount() > 1; }
    void setAntialiasing(bool enabled);
    int renderScale() const { return m_renderScale; }
    int shadowQuality() const { return m_shadowQuality; }
    void setRenderScale(int value);
    void setShadowQuality(int value);
    Q_INVOKABLE void previewAsset(const QString &id, double x, double y);
    Q_INVOKABLE void clearAssetPreview();
    wb::MeshPtr selectionProxy() const { return m_selectionProxy; }
    void refreshSelectionProxy();
    wb::MeshPtr ghostMesh() const { return m_ghostVisible ? m_ghostMesh : wb::MeshPtr{}; }
    QMatrix4x4 ghostBoundsPose() const { return m_ghostBoundsPose; }
    bool hasGhostBounds() const { return m_ghostVolume && (!m_ghostVisible || !m_ghostMesh); }
    QVector3D ghostMin() const { return m_ghostMin; }
    QVector3D ghostMax() const { return m_ghostMax; }
    QMatrix4x4 ghostTransform() const { return m_ghostTransform; }
    double sensitivity() const { return m_sensitivity; }
    void setRawInput(bool value);
    void setSensitivity(double value);
    bool flightInertia() const { return m_flightInertia; }
    void setFlightInertia(bool value);
    bool nativeEventFilter(const QByteArray &type, void *message, qintptr *result) override;
    void applyCamera(const QJsonObject &arguments);
    QJsonObject cameraState() const;
    QVariantMap gizmoOverlay() const;
    QVariantList creationOverlay() const;
    Q_INVOKABLE bool dropAsset(const QString &id, double x, double y);
    int gizmoMode() const { return m_gizmoMode; }
    Q_INVOKABLE void setGizmoMode(int mode);
    bool gizmoDragging() const { return m_gizmoDragging; }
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
    QString renderText() const;
    bool uploadFailed() const { return m_metrics->uploadFailed.load(); }
    std::shared_ptr<RenderMetrics> renderMetrics() const { return m_metrics; }
    Q_INVOKABLE void focusTarget();
    Q_INVOKABLE void jumpTo(int x, int z);
    QMatrix4x4 viewProjection() const;
    QVector3D camera() const { return m_camera; }
    QVector3D orbitPivot() const { return m_pivot; }
    wb::Hit hit() const { return m_hit; }
    std::shared_ptr<std::atomic_int> frameCounter() const { return m_frames; }
  signals:
    void metricsChanged();
    void editorChanged();
    void cameraChanged();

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
    QPointer<StructureEditor> m_builder;
    mutable uint64_t m_builderCacheRevision = ~uint64_t(0);
    mutable QMap<QString, std::pair<QVector3D, QVector3D>> m_builderBounds;
    mutable QMap<QString, std::vector<std::array<QVector3D, 4>>> m_builderMasks;
    mutable wb::SharedValues<wb::StructureBlock> m_builderSolidSource;
    mutable std::set<std::tuple<int, int, int>> m_builderSolid;
    QVector3D builderPoint(QPointF p, bool add, bool plane = false) const;
    std::pair<QVector3D, QVector3D> builderGround() const;
    bool builderPress(QMouseEvent *event);
    uint64_t m_builderBoxRevision = 0;
    bool m_builderPointerInside = false;
    QTimer m_builderRightTimer;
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
    QString m_builderControlKey;
    struct BuildingPreviewResult {
        wb::MeshPtr mesh;
        QMatrix4x4 matrix;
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
    wb::MeshPtr m_buildingMesh;
    QMatrix4x4 m_buildingMatrix;
    uint64_t m_buildingRequest = 0, m_buildingSession = 0;
    bool m_buildingPending = false;
    std::optional<wb::StructurePart> m_buildingRecipe;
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
    bool pressBuilderHandle(QPointF point);
    void moveBuilderHandle(QPointF point);
    void finishBuilderHandle(bool cancel = false);
    void updateBuilderHeight(QPointF point);
    QString pickBuilderBox(QPointF point) const;
    QVector3D m_builderHoverCell, m_builderEraseCell, m_builderBoxFrom, m_builderBoxTo;
    void updateBuilderHover(QPointF position);
    QVector3D builderBoxPoint(QPointF position) const;
    QPointF m_builderBoxStart, m_builderBoxEnd;
    void finishBuilderBox(bool cancel = false);
    int m_textureAnisotropy = 8;
    bool m_blockGrid = false, m_showInstanceIcons = true;
    int m_renderScale = 100, m_shadowQuality = 2;
    void updateRenderSize();
    QString m_ghostId, m_ghostName;
    QFutureWatcher<wb::MeshPtr> m_proxyWatcher;
    wb::MeshPtr m_selectionProxy;
    const void *m_proxyBlocks = nullptr;
    std::shared_ptr<const wb::AssetLibrary> m_proxyLibrary;
    wb::MeshPtr m_ghostMesh;
    QMatrix4x4 m_ghostTransform, m_ghostBoundsPose;
    bool m_ghostVisible = false;
    bool m_ghostVolume = false;
    QVector3D m_ghostMin, m_ghostMax;
    uint64_t m_ghostUntilRevision = 0;
    uint64_t m_ghostSourceRevision = 0;
    QFutureWatcher<wb::MeshPtr> m_ghostWatcher;
    QPointF projectPoint(QVector3D p, bool *visible = nullptr) const;
    bool pressGizmo(QPointF p);
    void moveGizmo(QPointF p);
    void finishGizmo(bool cancel = false);
    int hitGizmo(QPointF p, const QVariantMap &overlay) const;
    bool rotationVector(QPointF p, QVector3D &vector) const;
    QVector3D gizmoScaleSigns(const QString &id) const;
    bool creationGizmo(wb::TerrainInstance &transform, QVector3D &anchor, QString &kind) const;
    int m_gizmoMode = 0, m_gizmoAxis = -1, m_gizmoHover = -1;
    bool m_gizmoDragging = false;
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
    QVector3D m_gizmoVolumeSize;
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
    void changedCamera();
    void updatePreviewDetail();
    uint64_t m_detailRevision = ~uint64_t(0);
    void navigate(float dx, float dy);
    void beginRawInput();
    void endRawInput();
    Editor *m_editor = nullptr;
    QVector3D m_camera{80, 65, 100}, m_pivot{0, 20, 0};
    QVector3D m_velocity;
    bool m_flightInertia = true;
    float m_yaw = -38.66f, m_pitch = -19.36f, m_speed = 35;
    QPointF m_pointer, m_anchorGlobal;
    wb::Hit m_hit;
    QTimer m_timer, m_metricsTimer;
    QElapsedTimer m_toolCycleClock;
    bool m_toolCycleActive = false;
    int m_toolCycleLast = -1;
    std::shared_ptr<RenderMetrics> m_metrics = std::make_shared<RenderMetrics>();
    QElapsedTimer m_elapsed, m_stampClock;
    QSet<int> m_keys;
    Qt::MouseButtons m_buttons;
    bool m_sculpting = false, m_altNav = false, m_reverse = false;
    bool m_selecting = false;
    QPoint m_selectionStart;
    bool m_rawInput = true, m_rawActive = false;
    double m_sensitivity = .12;
    int m_rawPackets = 0;
    std::shared_ptr<std::atomic_int> m_frames = std::make_shared<std::atomic_int>(0);
};
