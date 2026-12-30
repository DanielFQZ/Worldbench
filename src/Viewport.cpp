#include "Viewport.h"
#include "ViewportRenderer.h"
#include <QCoreApplication>
#include <QCursor>
#include <QQuaternion>
#include <QSGGeometryNode>
#include <QPainter>
#include <QSGTextureMaterial>
#include <QSGVertexColorMaterial>
#include <QJsonArray>
#include <QKeySequence>
#include <QScopeGuard>
#include <QSettings>
#include <stdexcept>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#endif
#include <QFile>
#include <QMouseEvent>
#include <QQuickGraphicsConfiguration>
#include <QQuickWindow>
#include <QWheelEvent>
#include <QtConcurrent>
#include <QtMath>
#include <algorithm>
#include <array>
#include <cstring>
#include <rhi/qrhi.h>

namespace {
QFuture<wb::MeshPtr> prepareAssetGhost(const wb::World &source, const wb::StructureAsset &asset) {
    // The composed block list is copy-on-write. The editor's part tree is
    // unnecessary for drag previews and carve selection masks.
    wb::StructureAsset shape;
    shape.width = asset.width;
    shape.height = asset.height;
    shape.depth = asset.depth;
    shape.blocks = asset.blocks;
    return QtConcurrent::run([world = wb::assetPreviewWorld(source), shape = std::move(shape)]() mutable {
        try {
            return wb::buildAssetGhost(std::move(world), shape);
        } catch (const std::exception &) {
            return wb::MeshPtr{};
        }
    });
}

// Read launch overrides once. A subsequent choice in Preferences applies to
// all viewports, including asset editors that are opened later in this process.
int initialRendererMode() {
#ifdef Q_OS_WIN
    const int interop = qEnvironmentVariableIntValue("WB_DX12_INTEROP");
    if (interop == 2 && qEnvironmentVariableIntValue("WB_DX12_PRESENT") == 1)
        return qEnvironmentVariableIntValue("WB_DX12_RAYTRACING") == 1 ? 2 : 1;
    if (interop == 1 || interop == 2)
        return 0; // Keep native and offscreen validation independent of preferences.
    const int saved = QSettings().value("rendering/rendererMode", 0).toInt();
    if (saved == 1 || saved == 2)
        return saved;
#endif
    return 0;
}
QProperty<int> &sharedRendererMode() {
    static QProperty<int> mode(initialRendererMode());
    return mode;
}

// One scene graph batch for very dense networks. Every projected point
// remains selectable without allocating a QML control per distant node.
class NetworkDots final : public QQuickItem {
  public:
    explicit NetworkDots(QQuickItem *parent) : QQuickItem(parent) {
        setFlag(ItemHasContents);
        setClip(true);
    }
    struct Dot { QPointF pos; float radius; bool road; };
    std::vector<Dot> dots;
  protected:
    QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *) override {
        if (dots.empty()) { delete old; return nullptr; }
        auto *node = static_cast<QSGGeometryNode *>(old);
        if (!node) {
            node = new QSGGeometryNode;
            auto *geometry = new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(),0);
            geometry->setDrawingMode(QSGGeometry::DrawTriangles);
            node->setGeometry(geometry);
            node->setFlag(QSGNode::OwnsGeometry);
            node->setMaterial(new QSGVertexColorMaterial);
            node->setFlag(QSGNode::OwnsMaterial);
        }
        auto *geometry = node->geometry();
        geometry->allocate(int(dots.size())*12);
        auto *v = geometry->vertexDataAsColoredPoint2D();
        for (const auto &d : dots) {
            for (int pass=0;pass<2;++pass) {
                const float r=d.radius-pass*std::min(1.f,d.radius*.25f);
                for (auto offset : {QPointF(-r,0),QPointF(0,-r),QPointF(r,0),QPointF(r,0),QPointF(0,r),QPointF(-r,0)}) {
                    const auto p=d.pos+offset;
                    (v++)->set(float(p.x()),float(p.y()),pass?(d.road?239:95):28,
                               pass?(d.road?193:218):42,pass?(d.road?125:255):57,255);
                }
            }
        }
        node->markDirty(QSGNode::DirtyGeometry);
        return node;
    }
};
// A texture atlas for unselected, fixed-size instance badges. Keep the
// texture on the scene graph node so destroying a window releases its GPU copy.
class InstanceBadges final : public QQuickItem {
    static constexpr int side=26, kinds=5;
    struct Batch final : QSGGeometryNode {
        std::unique_ptr<QSGTexture> texture;
        QSGTextureMaterial ink;
        QSGGeometry mesh{QSGGeometry::defaultAttributes_TexturedPoint2D(),0};
        explicit Batch(QQuickWindow *window) {
            QImage image(side*kinds*3,side*2*3,QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter p(&image);
            p.setRenderHint(QPainter::Antialiasing);
            p.scale(3,3);
            const QColor cyan("#82cfdd");
            for(int row=0;row<2;++row) for(int i=0;i<kinds;++i) {
                p.save();
                p.translate(i*side+1,row*side+1);
                p.setBrush(QColor("#202c3b"));
                p.setPen(QPen(row?QColor("#74818d"):cyan,1));
                p.drawEllipse(QRectF(.5,.5,23,23));
                p.translate(4,4);
                p.scale(2./3.,2./3.);
                p.setPen(QPen(cyan,1.8,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
                p.setBrush(Qt::NoBrush);
                auto line=[&](std::initializer_list<QPointF> points) {
                    p.drawPolyline(points.begin(),int(points.size()));
                };
                switch(i) {
                case 0:
                    line({{2,19},{9,6},{13,13},{17,8},{22,19},{2,19}});
                    line({{7,10},{9,12},{11,10}});
                    break;
                case 1:
                    for (QPointF c : {QPointF(5,6),QPointF(5,18),QPointF(19,12)}) p.drawEllipse(c,3,3);
                    line({{8,6},{12,6},{12,18},{8,18}});
                    line({{12,12},{16,12}});
                    break;
                case 2:
                    line({{2,8},{12,3},{22,8},{12,13},{2,8}});
                    line({{2,12},{12,17},{22,12}});
                    line({{2,16},{12,21},{22,16}});
                    break;
                case 3:
                    line({{3,9},{12,14},{21,9},{21,17},{12,22},{3,17},{3,9}});
                    line({{12,14},{12,22}});
                    line({{3,9},{1,4},{10,1},{12,5},{14,1},{23,4},{21,9}});
                    line({{3,9},{12,5},{21,9}});
                    break;
                case 4:
                    line({{3,7},{12,2},{21,7},{21,17},{12,22},{3,17},{3,7},{12,12},{21,7}});
                    line({{12,12},{12,22}});
                    break;
                }
                p.restore();
            }
            p.end();
            texture.reset(window->createTextureFromImage(image));
            if (!texture) return;
            ink.setTexture(texture.get());
            ink.setFiltering(QSGTexture::Linear);
            mesh.setDrawingMode(QSGGeometry::DrawTriangles);
            setGeometry(&mesh);
            setMaterial(&ink);
        }
    };
  public:
    explicit InstanceBadges(QQuickItem *parent): QQuickItem(parent) {
        setFlag(ItemHasContents);
        setClip(true);
    }
    struct Badge { QPointF center; int kind; bool enabled; };
    std::vector<Badge> badges;
    static int kind(const QString &glyph) {
        if(glyph=="terrain") return 0;
        if(glyph=="graph" || glyph=="range") return 1;
        if(glyph=="material" || glyph=="materialRange") return 2;
        if(glyph=="open") return 3;
        if(glyph=="closed") return 4;
        return -1;
    }
  protected:
    QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *) override {
        if (badges.empty()) {delete old;return nullptr;}
        auto *node=old?static_cast<Batch *>(old):new Batch(window());
        if (!node->texture) {delete node;return nullptr;}
        node->mesh.allocate(int(badges.size())*6);
        auto *v=node->mesh.vertexDataAsTexturedPoint2D();
        for (const auto &badge:badges) {
            for (int corner : {0,1,2,2,1,3}) {
                const int x=corner&1,y=corner>>1;
                (v++)->set(float(badge.center.x())+(x-.5f)*side,float(badge.center.y())+(y-.5f)*side,
                           float(badge.kind+x)/kinds,((badge.enabled?0:1)+y)*.5f);
            }
        }
        node->markDirty(QSGNode::DirtyGeometry);
        return node;
    }
};
bool matchesShortcut(const QKeyEvent *event, const QString &sequence) {
    if (sequence.isEmpty())
        return false;
    const auto actual = QKeySequence(event->modifiers() | event->key());
    return QKeySequence::fromString(sequence, QKeySequence::PortableText).matches(actual) ==
           QKeySequence::ExactMatch;
}
} // namespace

Viewport::Viewport(QQuickItem *parent) : QQuickRhiItem(parent) {
    auto *dots = new NetworkDots(this);
    m_dotLayer = dots;
    auto *badges = new InstanceBadges(this);
    m_badgeLayer = badges;
    connect(this,&Viewport::iconProjectionChanged,dots,[this,dots,badges] {
        dots->setSize(size());
        badges->setSize(size());
        if (m_iconsDirty) {
            dots->dots.clear();
            badges->badges.clear();
            m_delegateMarkers.clear();
        }
        projectMarkers();
        dots->update();
        badges->update();
    });
    initializeBuildingPreview();
    m_rendererMode = sharedRendererMode().value();
    m_rendererStatus = m_rendererMode ? 1 : 0;
    m_metrics->rendererStatus = m_rendererStatus;
    m_rendererModeNotifier = sharedRendererMode().addNotifier([this] {
        m_rendererMode = sharedRendererMode().value();
        m_rendererStatus = m_rendererMode ? 1 : 0;
        m_metrics->rendererStatus = m_rendererStatus;
        m_restoreEffects.stop();
        updateRenderSize();
        emit rendererModeChanged();
        emit rendererStatusChanged();
    });
    m_textureAnisotropy = QSettings().value("rendering/textureAnisotropy", 8).toInt();
    if (m_textureAnisotropy != 1 && m_textureAnisotropy != 4 && m_textureAnisotropy != 8)
        m_textureAnisotropy = 8;
    m_showInstanceIcons = QSettings().value("rendering/instanceIcons", true).toBool();
    QSettings iconPreferences;
    m_showInstanceBounds = iconPreferences.value("rendering/instanceBounds", true).toBool();
    m_instanceIconOptions = iconPreferences.value("rendering/instanceIconOptions", int(DefaultIcons)).toInt()
                            & (DefaultIcons | SelectedIconsOnly);
    // Saved pre.65 filters could not include roads. Migrate once so an
    // explicit decision to hide the new category survives future launches.
    if (!iconPreferences.value("rendering/structureRoadIconsAvailable", false).toBool()) {
        if (iconPreferences.contains("rendering/instanceIconOptions")) {
            m_instanceIconOptions |= RoadIcons;
            iconPreferences.setValue("rendering/instanceIconOptions", m_instanceIconOptions);
        }
        iconPreferences.setValue("rendering/structureRoadIconsAvailable", true);
    }
    connect(this, &Viewport::cameraChanged, this, [this] { refreshIcons(); if (m_builder) update(); });
    connect(this, &Viewport::editorChanged, this, [this] { refreshIcons(true); });
    m_transparentWater = QSettings().value("rendering/transparentWater", false).toBool();
    m_blockGrid = QSettings().value("rendering/blockGrid", false).toBool();
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton | Qt::MiddleButton | Qt::BackButton | Qt::ForwardButton);
    refreshNavigationBindings();
    setAcceptHoverEvents(true);
    setFlag(ItemIsFocusScope);
    setKeepMouseGrab(true);
    // Screen-space markers must follow layout changes even with a static camera.
    connect(this, &QQuickItem::widthChanged, this, &Viewport::cameraChanged);
    connect(this, &QQuickItem::heightChanged, this, &Viewport::cameraChanged);
    connect(this, &QQuickItem::widthChanged, this, &Viewport::updateRenderSize);
    connect(this, &QQuickItem::heightChanged, this, &Viewport::updateRenderSize);
    connect(this, &QQuickItem::windowChanged, this, [this] {
        QObject::disconnect(m_navigationFrame);
        if (window())
            m_navigationFrame = connect(window(), &QQuickWindow::afterAnimating,
                                        this, &Viewport::advanceNavigation);
        if (window())
            connect(window(), &QWindow::screenChanged, this, &Viewport::updateRenderSize,
                    Qt::UniqueConnection);
        if (window() && !window()->isSceneGraphInitialized()) {
            auto config = window()->graphicsConfiguration();
            config.setTimestamps(true);
            window()->setGraphicsConfiguration(config);
        }
        updateRenderSize();
    });
    connect(&m_ghostWatcher, &QFutureWatcherBase::finished, this, [this] {
        auto mesh = m_ghostWatcher.future().takeResult();
        if (m_ghostId.isEmpty()) return; // World or catalog changed during the worker job.
        m_ghostMesh = std::move(mesh);
        refreshIcons(true);
        update();
    });
    connect(&m_proxyWatcher, &QFutureWatcherBase::finished, this, [this] {
        auto proxy = m_proxyWatcher.future().takeResult();
        if (m_proxyBlocks) m_selectionProxy = std::move(proxy);
        refreshSelectionProxy();
        update();
    });
    m_timer.setInterval(16);
    m_orbitSettle.setSingleShot(true);
    m_orbitSettle.setInterval(140);
    connect(&m_orbitSettle,&QTimer::timeout,this,&Viewport::updatePreviewDetail);
    connect(&m_timer, &QTimer::timeout, this, &Viewport::tick);
    m_elapsed.start();
    m_stampClock.start();
    m_timer.start();
    m_metricsTimer.setInterval(500);
    connect(&m_metricsTimer, &QTimer::timeout, this, [this] {
        if (m_buildingCommit && !holdingBuilding())
            clearBuildingHold();
        // A stationary scene may have no animation to trigger DXGI budget
        // recovery after another window releases memory.
        if ((m_rendererStatus == 9 || m_rendererStatus == 10) && isVisible() &&
            window() && window()->isActive() && window()->visibility() != QWindow::Minimized)
            update();
        emit metricsChanged();
    });
    m_metricsTimer.start();
    QSettings settings;
    m_snapEnabled = settings.value("input/transformSnap", false).toBool();
    m_rawInput = settings.value("input/raw", true).toBool();
    m_flightInertia = settings.value("input/flightInertia", true).toBool();
    m_sensitivity = std::clamp(settings.value("input/sensitivity", .12).toDouble(), .01, 1.0);
    setSampleCount(settings.value("rendering/antialiasing", true).toBool() ? 4 : 1);
    m_navigationScale=settings.value("rendering/navigationScale",true).toBool();
    m_screenGI=settings.value("rendering/screenGI",true).toBool();
    m_motionBlur=settings.value("rendering/motionBlur",false).toBool();
    m_motionBlurStrength=std::clamp(settings.value("rendering/motionBlurStrength",100).toInt(),25,200);
    m_restorePixels.setSingleShot(true);
    m_endBlur.setSingleShot(true);
    m_restoreEffects.setSingleShot(true);
    connect(&m_restoreEffects,&QTimer::timeout,this,[this] { update(); });
    m_recenterDetail.setSingleShot(true);
    connect(&m_recenterDetail,&QTimer::timeout,this,[this]{
        if (m_editor && m_centerRevision==m_editor->revision()) {
            m_centerRevision=~uint64_t(0);
            updatePreviewDetail();
        }
    });
    connect(&m_restorePixels,&QTimer::timeout,this,[this]{
        m_reducePixels=false;
        updateRenderSize();
    });
    connect(&m_endBlur,&QTimer::timeout,this,[this]{
        m_shutterFraction=0;
        update();
    });
    m_renderScale = std::clamp(settings.value("rendering/scale", 100).toInt(), 50, 100);
    m_shadowQuality = std::clamp(settings.value("rendering/shadowQuality", 2).toInt(), 0, 2);
    QCoreApplication::instance()->installNativeEventFilter(this);
}
void Viewport::setRendererMode(int mode) {
#ifdef Q_OS_WIN
    if (mode < 0 || mode > 2)
        return;
    QSettings().setValue("rendering/rendererMode", mode);
    sharedRendererMode() = mode;
#else
    Q_UNUSED(mode);
#endif
}
void Viewport::setNavigationScale(bool on) {
    if (m_navigationScale==on) return;
    m_navigationScale=on;
    QSettings().setValue("rendering/navigationScale",on);
    m_reducePixels=false;
    m_restorePixels.stop();
    updateRenderSize();
    emit cameraChanged();
}
void Viewport::setScreenGI(bool on) {
    if(m_screenGI==on) return;
    m_screenGI=on;
    QSettings().setValue("rendering/screenGI",on);
    update();
    emit cameraChanged();
}
void Viewport::setMotionBlur(bool on) {
    if(m_motionBlur==on) return;
    m_motionBlur=on;
    QSettings().setValue("rendering/motionBlur",on);
    m_endBlur.stop();
    m_shutterFraction=0;
    m_lastMotion.invalidate();
    update();
    emit cameraChanged();
}
void Viewport::setMotionBlurStrength(int value) {
    value=std::clamp(value,25,200);
    if(value==m_motionBlurStrength) return;
    m_motionBlurStrength=value;
    QSettings().setValue("rendering/motionBlurStrength",value);
    emit cameraChanged();
}
void Viewport::noteMotion() {
    if (m_builder || !window() || width()<1 || height()<1) return;
    const double elapsed=m_lastMotion.isValid() ? m_lastMotion.nsecsElapsed()/1e6 : 100.;
    m_lastMotion.start();
    if (m_motionBlur) {
        const auto f=forward();
        m_previousProjection=m_lastProjection;
        m_lastProjection=skyRays().inverted();
        m_cameraDelta=m_camera-m_lastCamera;
        const float alignment=QVector3D::dotProduct(f,m_lastForward);
        const bool cut=elapsed>=100. || m_lastViewport!=size() || alignment<.81f ||
                       m_cameraDelta.lengthSquared()>32*32;
        const bool moved=m_lastCamera!=m_camera || m_previousProjection!=m_lastProjection;
        m_lastViewport=size();
        m_lastForward=f;
        m_lastCamera=m_camera;
        if (cut || !moved) {
            m_shutterFraction=0;
            m_endBlur.stop();
        } else {
            // A short exposure independent of refresh rate. Only current color is sampled.
            m_shutterFraction=float(.045*m_motionBlurStrength/std::clamp(elapsed,4.,60.));
            m_endBlur.start(28);
        }
    }
    if (elapsed>=100.) return;
    // Restore deferred far shadows and DXR together, including on a static
    // viewport with no water animation, shutter or resolution scaling.
    m_restoreEffects.start(120);
    if (m_navigationScale) {
        const double factor=window()->devicePixelRatio()*m_renderScale/100.;
        if(width()*height()*factor*factor>3700000.) {
            if(!m_reducePixels) {
                m_reducePixels=true;
                updateRenderSize();
            }
            m_restorePixels.start(300);
        }
    }
}
void Viewport::updateRenderSize() {
    const double dpr=window()?window()->devicePixelRatio():1.;
    double scale=dpr*m_renderScale/100.;
    if(m_reducePixels && width()>0 && height()>0)
        scale=std::min(scale,std::max(dpr*.65,std::sqrt(3100000./(width()*height()))));
    // Keep very large / high-DPI windows within the producer target budget.
    // Use the same effective viewport for Qt fallback and selection outlines.
    if (m_rendererMode && width()>0 && height()>0 &&
        (std::ceil(width()*scale)>4096 || std::ceil(height()*scale)>4096 ||
         std::ceil(width()*scale)*std::ceil(height()*scale)>9*1024*1024)) {
        scale=std::min({scale,4096./width(),4096./height(),
                        std::sqrt((9.*1024*1024-8192)/(width()*height()))});
    }
    const bool native=scale>=dpr;
    setFixedColorBufferWidth(native ? 0 : std::max(1,int(std::ceil(width()*scale))));
    setFixedColorBufferHeight(native ? 0 : std::max(1,int(std::ceil(height()*scale))));
    update();
}
void Viewport::setRenderScale(int value) {
    value = std::clamp(value, 50, 100);
    if (m_renderScale == value)
        return;
    m_renderScale = value;
    QSettings().setValue("rendering/scale", value);
    updateRenderSize();
    emit cameraChanged();
}
void Viewport::setShadowQuality(int value) {
    value = std::clamp(value, 0, 2);
    if (m_shadowQuality == value)
        return;
    m_shadowQuality = value;
    QSettings().setValue("rendering/shadowQuality", value);
    update();
    emit cameraChanged();
}
void Viewport::setTextureAnisotropy(int value) {
    if ((value != 1 && value != 4 && value != 8) || value == m_textureAnisotropy)
        return;
    m_textureAnisotropy = value;
    QSettings().setValue("rendering/textureAnisotropy", value);
    emit cameraChanged();
    update();
}
void Viewport::setShowInstanceBounds(bool enabled) {
    if (m_showInstanceBounds == enabled) return;
    m_showInstanceBounds = enabled;
    QSettings().setValue("rendering/instanceBounds", enabled);
    emit showInstanceBoundsChanged();
    update();
}
void Viewport::setShowInstanceIcons(bool enabled) {
    if (m_showInstanceIcons == enabled)
        return;
    m_showInstanceIcons = enabled;
    if (!enabled && cursor().shape()==Qt::PointingHandCursor) unsetCursor();
    QSettings().setValue("rendering/instanceIcons", enabled);
    refreshIcons(true);
    emit cameraChanged();
    update();
}
void Viewport::setInstanceIconOptions(int flags) {
    flags &= DefaultIcons | SelectedIconsOnly;
    if (flags == m_instanceIconOptions)
        return;
    m_instanceIconOptions = flags;
    QSettings().setValue("rendering/instanceIconOptions", flags);
    refreshIcons(true);
    emit instanceIconOptionsChanged();
    emit cameraChanged();
}
void Viewport::refreshIcons(bool force) {
    // cameraChanged also carries hover/readout updates. Never regenerate a
    // network or thousands of marker coordinates just to move the pointer.
    const auto matrix = viewProjection();
    const bool ghost = hasGhostBounds();
    const auto offset = groupMoveOffset();
    if (!force && !ghost && !m_iconGhost && m_iconGroupOffset == offset && m_iconDragging == m_gizmoDragging &&
        matrix == m_iconMatrix && m_iconSize == size())
        return;
    if (force || ghost || m_iconGhost || m_iconDragging != m_gizmoDragging)
        m_anchorsDirty = true;
    if (force) m_gizmoIndices = {};
    m_iconGroupOffset = offset;
    m_iconMatrix = matrix;
    m_iconSize = size();
    m_iconGhost = ghost;
    m_iconDragging = m_gizmoDragging;
    m_iconsDirty = true;
    m_metrics->iconMicros = 0;
    m_metrics->iconTerrainSkips = 0;
    m_denseTargets.clear();
    m_iconRevision = (m_iconRevision == std::numeric_limits<int>::max()) ? 0 : m_iconRevision + 1;
    emit iconProjectionChanged();
}
void Viewport::setTransparentWater(bool enabled) {
    if (m_transparentWater == enabled) return;
    m_transparentWater = enabled;
    QSettings().setValue("rendering/transparentWater", enabled);
    emit transparentWaterChanged();
    update();
}
void Viewport::setBlockGrid(bool enabled) {
    if (m_blockGrid == enabled)
        return;
    m_blockGrid = enabled;
    QSettings().setValue("rendering/blockGrid", enabled);
    emit cameraChanged();
    update();
}
void Viewport::setAntialiasing(bool enabled) {
    const bool current = sampleCount() > 1;
    if (current == enabled)
        return;
    QSettings settings;
    settings.setValue("rendering/antialiasing", enabled);
    setSampleCount(enabled ? 4 : 1);
    emit cameraChanged();
    update();
}
QQuickRhiItemRenderer *Viewport::createRenderer() {
    return createTerrainRenderer();
}
void Viewport::setEditor(Editor *e) {
    if (m_editor == e)
        return;
    stopInput();
    if (m_editor)
        disconnect(m_editor, nullptr, this, nullptr);
    m_hit = {};
    m_editor = e;
    m_proxyBlocks = nullptr;
    m_proxyLibrary.reset();
    m_selectionProxy.reset();
    m_ghostId.clear();
    m_ghostMesh.reset();
    m_mapMarkerHeights.clear();
    invalidateMapOverlay();
    m_mapOcclusion.clear();
    m_mapSight.clear();
    refreshNavigationBindings();
    m_iconHeights.clear();
    m_iconTerrainCeilings.clear();
    m_iconObjectCeilings.clear();
    m_invalidIconScene.reset();
    m_centerRevision=~uint64_t(0);
    if (e) {
        e->setCameraController(this);
        connect(e,&Editor::mapLayoutChanged,this,[this] {
            m_savedOverlay.reset();
            update();
        });
        connect(e,&Editor::changed,this,[this] {
            if (m_editor->tool()!=8 && (m_savedOverlay || m_draftOverlay || !m_overlayDraft.isEmpty())) {
                invalidateMapOverlay();
                update();
            }
        });
        connect(e, &Editor::shortcutsChanged, this, &Viewport::refreshNavigationBindings);
        connect(e, &Editor::brushPreviewChanged, this, [this] { update(); });
        connect(e, &Editor::strokeFinishing, this, [this] {
            // Selection/tool changes finish the captured target before switching.
            // A stamp failure can arrive while draining: discard remaining input.
            if (!m_drainingPaint)
                drainPaint(true);
            m_paintQueue.clear();
            m_releasePending = false;
            m_sculpting = false;
        });
        connect(e, &Editor::sceneChanged, this, [this] {
            if (!m_builder && m_showInstanceIcons && (m_iconWorldRevision!=m_editor->revision() ||
                m_iconGeneration.lock()!=m_editor->world().generated))
                refreshIcons(true);
            if (m_ghostUntilRevision && !m_ghostVisible &&
                m_editor->scene()->sourceRevision >= m_ghostUntilRevision)
                clearAssetPreview();
            const auto scene = m_editor->scene();
            if (!scene->provisional && !scene->farTiles.empty() &&
                m_detailRevision != scene->sourceRevision) {
                m_detailRevision = scene->sourceRevision;
                updatePreviewDetail();
            }
            update();
        });
        connect(e, &Editor::worldReset, this, [this] {
            m_volumeEdit.reset();
            m_proxyBlocks = nullptr;
            m_proxyLibrary.reset();
            m_selectionProxy.reset();
            m_planeBoundary = {};
            m_hit = {};
            m_iconHeights.clear();
            m_iconTerrainCeilings.clear();
            m_iconObjectCeilings.clear();
            // worldReset invalidates even a scene whose numeric revision is
            // unchanged. Until a new mesh is published, use live columns.
            m_invalidIconScene=m_editor->scene();
            m_mapMarkerHeights.clear();
            m_mapOcclusion.clear();
            m_mapSight.clear();
            invalidateMapOverlay();
            m_anchorsDirty=m_iconsDirty=true;
            m_centerRevision=~uint64_t(0);
            m_detailRevision = ~uint64_t(0);
            clearAssetPreview();
            m_ghostId.clear();
            m_ghostMesh.reset();
        });
        connect(e, &Editor::catalogChanged, this, [this] {
            // Palette slots belong to the previous world. QML can request
            // hitText between the catalog notification and the camera reset.
            m_hit = {};
            clearAssetPreview();
            m_ghostId.clear();
            m_ghostMesh.reset();
        });
        connect(e, &Editor::placementChanged, this, [this] {
            if (m_volumeEdit && (m_volumeEdit->revision != m_editor->revision() ||
                m_editor->selectedNode() != m_volumeEdit->original.id || !editableVolume() ||
                m_editor->commandBusy() || m_editor->exportBusy()))
                m_volumeEdit.reset();
            // Editor::changed also emits this on preview streaming. Preserve
            // the voxel cache until the world or generated layer changes.
            refreshIcons(true);
            refreshSelectionProxy();
            update();
            emit cameraChanged();
        });
        connect(e, &Editor::worldReset, this, [this] {
            if (m_editor->world().savedCamera.isEmpty())
                resetCamera();
            else
                applyCamera(m_editor->world().savedCamera);
        });
        if (e->inspectionOnly())
            resetCamera();
    }
    emit editorChanged();
    update();
}
void Viewport::refreshSelectionProxy() {
    if (!m_editor || m_proxyWatcher.isRunning())
        return;
    const auto &world = m_editor->pickWorld();
    const wb::StructureAsset *source = nullptr;
    for (const auto &p : world.creation.presets)
        if (p.id == m_editor->selectedNode() && p.enabled)
            for (const auto &a : world.creation.assets)
                if (a.id == p.assetId && a.placement == "carve")
                    source = &a;
    const auto identity = source ? source->blocks.identity() : nullptr;
    if (identity == m_proxyBlocks && (!source || world.assets == m_proxyLibrary))
        return;
    m_proxyBlocks = identity;
    m_proxyLibrary = source ? world.assets : nullptr;
    m_selectionProxy.reset();
    if (source)
        m_proxyWatcher.setFuture(prepareAssetGhost(world, *source));
}
QString Viewport::cameraText() const {
    return QString("X %1   Y %2   Z %3   |   速度 %4")
        .arg(m_camera.x(), 0, 'f', 1)
        .arg(m_camera.y(), 0, 'f', 1)
        .arg(m_camera.z(), 0, 'f', 1)
        .arg(m_speed, 0, 'f', 0);
}
QString Viewport::hitText() const {
    if (!m_editor || !m_hit.valid) return "指向体素以雕刻";
    const auto &world = m_editor->pickWorld();
    return size_t(m_hit.block) < world.palette.size() && world.contains(m_hit.x, m_hit.y, m_hit.z)
               ? QString("%1 · (%2, %3, %4)%5")
                     .arg(world.palette[m_hit.block].label())
                     .arg(m_hit.x)
                     .arg(m_hit.y)
                     .arg(m_hit.z)
                     .arg(!m_editor->previewContains(m_hit.x, m_hit.z) &&
                                  (m_editor->tool() == 0 || m_editor->tool() == 1 || m_editor->tool() == 5)
                              ? " · 远处精确落点 / 范围以实际格数为准"
                              : "")
               : "指向体素以雕刻";
}
QVector3D Viewport::forward() const {
    float y = qDegreesToRadians(m_yaw), p = qDegreesToRadians(m_pitch);
    return {std::sin(y) * std::cos(p), std::sin(p), -std::cos(y) * std::cos(p)};
}
QVector3D Viewport::right() const {
    return QVector3D::crossProduct(forward(), {0, 1, 0}).normalized();
}
// A ray is a direction. Keep translation and dynamic near/far distances
// out of the inverse so even a long flight cannot shift the sky.
QMatrix4x4 Viewport::skyRays() const {
    QMatrix4x4 v, p;
    v.lookAt({}, forward(), {0, 1, 0});
    p.perspective(60, float(std::max(1., width()) / std::max(1., height())), 1.f, 2.f);
    return (p * v).inverted();
}
QMatrix4x4 Viewport::viewProjection() const {
    QMatrix4x4 v, p;
    v.lookAt({}, forward(), {0, 1, 0});
    v.translate(-m_camera);
    float nearPlane = std::clamp((m_camera.y() - wb::World::MaxY) * .002f, .15f, 64.f);
    float farPlane = 3000;
    if (m_editor && !m_editor->inspectionOnly()) {
        const auto &w = m_editor->world();
        QVector3D center(float(w.originX + w.width / 2), 128, float(w.originZ + w.depth / 2));
        farPlane = std::max(3000.f, (m_camera - center).length() +
                                        std::hypot(float(w.width), float(w.depth)) + 1024.f);
    }
    p.perspective(60, float(std::max(1., width()) / std::max(1., height())), nearPlane, farPlane);
    return p * v;
}
#include "ViewportVolume.inc"

QString Viewport::pickCreation(QPointF position) const {
    const auto &world = m_editor->pickWorld();
    QString selected;
    float limit = std::numeric_limits<float>::max();
    if (m_hit.valid) {
        limit = (m_hit.position - m_camera).length() + .05f;
        if (world.generated) {
            const auto key = world.key(m_hit.x, m_hit.y, m_hit.z);
            const auto found = world.generated->objectCells.get(key);
            if (found && !world.explicitOverride(key))
                selected = world.generated->objects[*found].ownerId;
        }
    }
    const auto view = viewProjection();
    for (const auto &volume : m_editor->renderCreation().volumes) {
        if (!volume.visible)
            continue;
        volumeEdgeHits(volume,view,size(),position,false,[&](QVector3D hit,int,double) {
            const float distance = (hit-m_camera).length();
            if (distance<limit) {
                limit = distance;
                selected = volume.id;
            }
        });
    }
    return selected;
}
void Viewport::pick(QPointF pos) {
    m_metrics->pickMicros = 0;
    if (m_sculpting && pos == m_pointer && m_editor &&
        (m_editor->tool() == 0 || m_editor->tool() == 1 || m_editor->tool() == 5) && m_hit.valid &&
        m_editor->world().contains(m_hit.x,m_hit.y,m_hit.z)) {
        if (m_hit.block != wb::Water) {
            const auto &w = m_editor->pickWorld();
            m_hit.y = w.brushHeight(m_hit.x, m_hit.z);
            m_hit.position = {m_hit.x + .5f, float(m_hit.y + 1), m_hit.z + .5f};
            m_hit.block = w.brushBlock(m_hit.x, m_hit.y, m_hit.z, m_hit.y);
            m_hit.normal = {0, 1, 0};
        }
        update();
        emit cameraChanged();
        return;
    }
    m_pointer = pos;
    if (!m_editor || width() < 1 || height() < 1)
        return;
    const auto inv = viewProjection().inverted();
    QVector4D farPoint =
        inv * QVector4D(float(pos.x() / width() * 2 - 1), float(1 - pos.y() / height() * 2), 1, 1);
    const auto &world = m_editor->pickWorld();
    const QVector3D center(float(world.originX + world.width / 2), 128,
                           float(world.originZ + world.depth / 2));
    const float distance =
        (m_camera - center).length() + std::hypot(float(world.width), float(world.depth)) + 1024.f;
    // All terrain brushes query authoritative voxels. Edited distant chunks
    // publish their own geometry, so picking must not depend on camera residency.
    QElapsedTimer timer;
    timer.start();
    const bool brush = m_editor->tool() >= 0 && m_editor->tool() <= 5;
    std::span<const int16_t> ceilings;
    if (!brush && !m_builder && !m_editor->commandBusy() && !m_editor->terrainSolo() &&
        world.heights.instances.size() >= 8 && &world == &m_editor->world()) {
        // The terrain ranges are valid independently of the icon visibility
        // setting. Never carry them across edits, resets or generated layers.
        cacheIconTerrainCeilings(world);
        ceilings = m_iconTerrainCeilings;
    }
    m_hit = world.raycast(m_camera, farPoint.toVector3DAffine() - m_camera, distance,
                          brush, bool(m_builder), ceilings);
    m_metrics->pickMicros = int(timer.nsecsElapsed()/1000);
    update();
    emit cameraChanged();
}
void Viewport::changedCamera() {
    m_pitch = std::clamp(m_pitch, -89.f, 89.f);
    // Raw mouse packets can arrive faster than frames. Keep the pivot and
    // displayed terrain stable while the camera travels around it.
    if (!m_builder && m_gesture != Gesture::None) {
        m_orbitFramePending=true;
        m_orbitSettle.start();
        update();
        return;
    }
    m_orbitSettle.stop();
    noteMotion();
    updatePreviewDetail();
    if (m_builderPointerInside)
        updateBuilderHover(m_pointer);
    pick(m_pointer);
    update();
}
void Viewport::paintTo(const wb::Hit &hit, bool endpoint) {
    if (!m_editor || !m_sculpting)
        return;
    if (!hit.valid) {
        m_strokeAnchor = {};
        m_strokeTravel = 0;
        return;
    }
    if (!m_strokeAnchor.valid) {
        m_paintQueue.emplace_back(hit, m_reverse);
        m_strokeAnchor = hit;
        m_strokeTravel = 0;
        m_stampClock.restart();
        drainPaint();
        return;
    }
    const auto start = m_strokeAnchor;
    const QVector3D from(start.x + .5f, start.y + .5f, start.z + .5f);
    const QVector3D to(hit.x + .5f, hit.y + .5f, hit.z + .5f);
    const bool surface = m_editor->tool() <= 1 || m_editor->tool() == 5;
    const double length = surface ? std::hypot(to.x() - from.x(), to.z() - from.z()) : (to - from).length();
    const double spacing = std::max(1., m_editor->radius() * .5);
    for (double at = spacing - m_strokeTravel; at <= length + 1e-7 && length > 0; at += spacing) {
        const auto point = from + (to - from) * float(std::clamp(at / length, 0., 1.));
        auto sample = hit;
        sample.x = int(std::floor(point.x()));
        sample.z = int(std::floor(point.z()));
        sample.y = int(std::floor(point.y())); // Resolve current surface only inside the paced consumer.
        sample.position = {sample.x + .5f, sample.y + .5f, sample.z + .5f};
        if (surface)
            sample.normal = {0, 1, 0};
        m_paintQueue.emplace_back(sample, m_reverse);
    }
    m_strokeTravel = std::fmod(m_strokeTravel + length, spacing);
    m_strokeAnchor = hit;
    if (endpoint && m_strokeTravel > 1e-6) {
        m_paintQueue.emplace_back(hit, m_reverse);
        m_strokeTravel = 0;
        m_stampClock.restart();
    }
    drainPaint();
}
void Viewport::drainPaint(bool all) {
    if (m_drainingPaint || !m_editor)
        return;
    m_drainingPaint = true;
    QElapsedTimer budget;
    budget.start();
    while (!m_paintQueue.empty()) {
        auto [hit, reverse] = m_paintQueue.front();
        m_paintQueue.pop_front();
        if (m_editor->tool() <= 1 || m_editor->tool() == 5) {
            const auto &world = m_editor->pickWorld();
            hit.y = world.brushHeight(hit.x, hit.z);
            hit.position.setY(hit.y + .5f);
        }
        m_editor->stamp(hit, reverse);
        m_stampClock.restart();
        if (!all && budget.elapsed() >= 4)
            break;
    }
    m_drainingPaint = false;
    if (!all && m_paintQueue.empty() && m_releasePending) {
        m_releasePending = false;
        m_sculpting = false;
        m_editor->endStroke(true);
    }
}
void Viewport::updatePreviewDetail() {
    QElapsedTimer timer;
    timer.start();
    const auto report = qScopeGuard([&] { m_metrics->detailMicros = int(timer.nsecsElapsed()/1000); });
    if (m_orbitSettle.isActive()) return;
    if (m_editor && !m_editor->inspectionOnly()) {
        const auto &w = m_editor->world();
        const float px = std::clamp(m_camera.x(), float(w.originX), float(w.originX + w.width - 1));
        const float pz = std::clamp(m_camera.z(), float(w.originZ), float(w.originZ + w.depth - 1));
        QVector3D nearest(px, float(w.height(int(px), int(pz)) + 1), pz);
        float best = (nearest - m_camera).lengthSquared();
        const float range = m_editor->exactRadiusChunks() * 16.f + 32.f;
        if (best >= range * range) {
            auto consider = [&](QVector3D lo, QVector3D hi) {
                QVector3D q;
                for (int i = 0; i < 3; ++i)
                    q[i] = std::clamp(m_camera[i], lo[i], hi[i]);
                float d = (q - m_camera).lengthSquared();
                if (d < best) {
                    best = d;
                    nearest = q;
                }
            };
            const auto scene = m_editor->scene();
            for (const auto &tile : scene->farTiles) {
                if (!tile.mesh ||
                    !tile.area.adjusted(-range, -range, range, range).contains(int(px), int(pz)))
                    continue;
                const int stride = (tile.area.width() + 15) / 16;
                for (size_t i = 0; i < tile.mesh->terrainRanges.size(); ++i) {
                    auto heights = tile.mesh->terrainRanges[i];
                    float x = tile.area.x() + int(i % stride) * 16, z = tile.area.y() + int(i / stride) * 16;
                    consider({x, float(heights.low), z}, {x + 16, float(heights.high), z + 16});
                }
            }
            for (const auto &obj : scene->objects) {
                QVector3D offset = obj.meshOffset;
                if (obj.id == obj.ownerId)
                    for (const auto &placement : scene->creation.presets)
                        if (placement.id == obj.id) {
                            offset = placement.position - obj.placement.position;
                            break;
                        }
                consider(obj.mesh->lower + offset, obj.mesh->upper + offset);
            }
            for (int z = wb::floorDiv(int(std::floor(m_camera.z() - range)), 16);
                 z <= wb::floorDiv(int(std::floor(m_camera.z() + range)), 16); ++z)
                for (int x = wb::floorDiv(int(std::floor(m_camera.x() - range)), 16);
                     x <= wb::floorDiv(int(std::floor(m_camera.x() + range)), 16); ++x) {
                    auto chunk = scene->editedBounds.find({x, z});
                    if (chunk != scene->editedBounds.end())
                        for (const auto &[section, box] : chunk->second)
                            consider(box.first, box.second);
                }
        }
        const bool exact=best < range * range;
        const bool wasExact=m_editor->exactPreviewEnabled();
        m_editor->setExactPreviewEnabled(exact);
        const QPoint center(int(nearest.x()),int(nearest.z()));
        // Keep the current exact window while the camera is well inside it.
        // Always re-center after continuous motion stops, or after any edit.
        const int margin=std::min(3,m_editor->exactRadiusChunks()/2)*16;
        const auto delta=center-m_detailCenter;
        if (exact && wasExact && !m_builder && !m_sculpting && margin>0 &&
            m_lastMotion.isValid() && m_lastMotion.elapsed()<100 &&
            m_centerRevision==m_editor->revision() &&
            std::max(std::abs(delta.x()),std::abs(delta.y()))<margin &&
            m_editor->previewContains(center.x(),center.y())) {
            if (!delta.isNull()) m_recenterDetail.start(165);
            return;
        }
        m_recenterDetail.stop();
        m_centerRevision=m_editor->revision();
        m_detailCenter=center;
        m_editor->setPreviewCenter(center.x(),center.y());
    }
}
void Viewport::resetCamera() {
    m_focusedPlacement.clear();
    stopInput();
    const auto &w = m_editor->world();
    if (m_editor->inspectionOnly() && !w.heights.instances.empty()) {
        m_pivot = {};
        m_camera = {70, 54, 80};
        const auto direction = (-m_camera).normalized();
        m_yaw = qRadiansToDegrees(std::atan2(direction.x(), -direction.z()));
        m_pitch = qRadiansToDegrees(std::asin(direction.y()));
        m_speed = 30;
        changedCamera();
        return;
    }
    if (m_editor->inspectionOnly() && !w.creation.assets.empty()) {
        const auto &asset = w.creation.assets.front();
        m_pivot = {0, -63.f + asset.height * .5f, 0};
        const float extent = std::max({asset.width, asset.depth, asset.height}) * 1.8f;
        m_camera = m_pivot + QVector3D(extent * .65f, extent * .42f, extent * .8f);
        const auto direction = (m_pivot - m_camera).normalized();
        m_yaw = qRadiansToDegrees(std::atan2(direction.x(), -direction.z()));
        m_pitch = qRadiansToDegrees(std::asin(direction.y()));
        m_speed = std::max(3.f, extent * .3f);
        changedCamera();
        return;
    }
    if (w.width > 256 || w.depth > 256) {
        frameWorld();
        return;
    }
    m_pivot = {float(w.originX + w.width / 2),
               float(w.height(w.originX + w.width / 2, w.originZ + w.depth / 2)),
               float(w.originZ + w.depth / 2)};
    const float extent = float(std::min(128, std::max(w.width, w.depth)));
    m_camera = m_pivot + QVector3D(extent * .625f, 45, extent * .78125f);
    const auto f = (m_pivot - m_camera).normalized();
    m_yaw = qRadiansToDegrees(std::atan2(f.x(), -f.z()));
    m_pitch = qRadiansToDegrees(std::asin(f.y()));
    m_speed = 35;
    changedCamera();
}
QString Viewport::renderText() const {
    const QString state = m_metrics->uploadFailed
                              ? QString("显存上传未完成，保留上一画面（新旧网格峰值 %1 GiB / 额度 %2 GiB）· ")
                                    .arg(m_metrics->uploadPeakBytes.load() / 1073741824., 0, 'f', 2)
                                    .arg(m_metrics->gpuBudgetBytes.load() / 1073741824., 0, 'f', 2)
                          : m_metrics->uploadPending ? "分批上传中，保留完整画面 · "
                                                     : "";
    return state +
           QString("CPU提交 %1 ms · 上传 %2 MiB · 网格/颜色 %3 MiB · %4 次绘制 · 光影目标 %5 MiB · GPU %6 ms "
                   "· %7×%8 · 资产LOD %9")
               .arg(m_metrics->submitMicros.load() / 1000., 0, 'f', 2)
               .arg(m_metrics->uploadKiB.load() / 1024., 0, 'f', 1)
               .arg(m_metrics->residentKiB.load() / 1024., 0, 'f', 1)
               .arg(m_metrics->draws.load())
               .arg(m_metrics->effectKiB.load() / 1024., 0, 'f', 1)
               .arg(m_metrics->gpuMicros.load() / 1000., 0, 'f', 2)
               .arg(m_metrics->pixelWidth.load())
               .arg(m_metrics->pixelHeight.load())
               .arg(m_metrics->objectLods.load());
}
// The editor grid lives in the scene's XZ plane. Use the same basis and
// field of view for handles, mouse rays and the rendered scene.
QVariantMap Viewport::partitionCamera() const {
    const auto f=forward(), r=right(), u=QVector3D::crossProduct(r,f);
    return {{"eye",m_camera},{"front",f},{"right",r},{"up",u},
            {"focal",height()*.5/std::tan(qDegreesToRadians(30.))}};
}
QVariantMap Viewport::mapMarkerPoint(QPointF point, bool allowGap) const {
    if (!m_editor || m_builder || m_editor->tool()!=8 || width()<1 || height()<1 ||
        !std::isfinite(point.x()) || !std::isfinite(point.y()) || !boundingRect().contains(point)) return {};
    const auto &w=m_editor->world();
    const auto f=forward(), r=right(), u=QVector3D::crossProduct(r,f);
    const float focal=float(height()*.5/std::tan(qDegreesToRadians(30.)));
    const auto ray=f+r*float(point.x()-width()*.5)/focal-u*float(point.y()-height()*.5)/focal;
    const auto hit=w.raycast(m_camera,ray,150000.f);
    if (hit.valid) return {{"x",hit.x},{"z",hit.z}};
    // Fill and polygon markers can span ungenerated gaps. They still need
    // a world-space cursor there, even without any triangles to pick.
    if (!allowGap || std::abs(ray.y())<.0001f) return {};
    const double t=(std::max(w.heights.baseHeight,w.seaLevel)+1.-m_camera.y())/ray.y();
    if (!(t>0 && t<150000)) return {};
    const auto x=m_camera.x()+ray.x()*t, z=m_camera.z()+ray.z()*t;
    if (std::abs(x)>29999984 || std::abs(z)>29999984) return {};
    return {{"x",int(std::floor(x))},{"z",int(std::floor(z))}};
}
double Viewport::mapMarkerHeight(int x, int z, bool spawn) const {
    if (!m_editor) return 0;
    const auto &w=m_editor->world();
    if (!w.visiblePartition(x,z)) return std::max(w.heights.baseHeight,w.seaLevel)+1.;
    if (spawn) {
        int y=wb::World::MaxY;
        while (y>wb::World::MinY && w.isAir(w.block(x,y-1,z))) --y;
        return y;
    }
    // Camera movement only changes projection. A new terrain revision or
    // procedural layer can change both bed and water surface heights.
    checkMapSurface();
    const int column=w.column(x,z);
    const auto found=m_mapMarkerHeights.constFind(column);
    if (found!=m_mapMarkerHeights.cend()) return *found;
    const int ground=w.height(x,z);
    const int top=w.columnTop(x,z,ground);
    double level=top+1.;
    if (const auto *c=w.channel(column); c && c->curtain>ground && c->curtain>=top)
        level=c->curtain+.875;
    if (top<w.seaLevel && !w.seaExcluded(x,z)) level=std::max(level,w.seaLevel+.875);
    if (m_mapMarkerHeights.size()>=65536) m_mapMarkerHeights.clear();
    m_mapMarkerHeights.insert(column,level);
    return level;
}

QVariantList Viewport::mapMarkerPath(const QVariantList &corners, bool closed, int budget) const {
    if (!m_editor || m_builder || width()<1 || height()<1 || corners.size()<2 || corners.size()>257) return {};
    // Sample the surface for display without altering the user's XZ polygon.
    std::vector<QPointF> points;
    points.reserve(corners.size()+1);
    for (const auto &corner:corners) {
        const auto pair=corner.toList();
        if (pair.size()!=2) return {};
        const QPointF p(pair[0].toDouble(),pair[1].toDouble());
        if (!(std::abs(p.x())<=29999984 && std::abs(p.y())<=29999984)) return {};
        points.push_back(p);
    }
    if (closed) points.push_back(points.front());
    double length=0;
    for (size_t i=1; i<points.size(); ++i) length+=QLineF(points[i-1],points[i]).length();
    const double step=std::max(1.,length/std::clamp(budget,1,8192));
    const auto front=forward(), side=right(), up=QVector3D::crossProduct(side,front);
    const double focal=height()*.5/std::tan(qDegreesToRadians(30.));
    const QPointF center(width()*.5,height()*.5);
    const auto project=[&](QPointF p, double y) {
        const double x=p.x()+.5-m_camera.x(), z=p.y()+.5-m_camera.z();
        y-=m_camera.y();
        const auto dot=[&](QVector3D axis){return axis.x()*x+axis.y()*y+axis.z()*z;};
        const double depth=dot(front);
        // Break the trace behind the camera to avoid projecting across the screen.
        if (depth<.15) return QVariant{};
        const double scale=focal/depth;
        return QVariant::fromValue(center+QPointF(dot(side)*scale,-dot(up)*scale));
    };
    QVariantList path;
    for (size_t i=1; i<points.size(); ++i) {
        const QLineF edge(points[i-1],points[i]);
        const int count=std::max(1,int(std::ceil(edge.length()/step)));
        // Keep the exact horizontal position, even on diagonals. Collapse
        // flat runs so a flat 8K edge needs only its two endpoints.
        int flat=0;
        double previous=0;
        for (int j=0;j<=count;++j) {
            const auto p=edge.pointAt(double(j)/count);
            const double y=mapMarkerHeight(qRound(p.x()),qRound(p.y()),false);
            flat=j && previous==y ? flat+1 : 0;
            previous=y;
            if (j==0 && i>1) continue;
            const auto v=project(p,y);
            if (flat>=2 && path.last().isValid()==v.isValid()) path.last()=v;
            else path.push_back(v);
        }
    }
    return path;
}
#include "ViewportMapOverlay.inc"

void Viewport::framePartitions() {
    if(!m_editor || m_builder || m_editor->tool()<7)return;
    stopInput();
    const auto &w=m_editor->world();
    const float level=std::max(w.heights.baseHeight,w.seaLevel)+1.f;
    const auto aspect=float(std::max(1.,width())/std::max(1.,height()));
    const float radius=std::max(float(w.depth),w.width/std::max(.05f,aspect))*.5f;
    m_pivot={w.originX+w.width*.5f,level,w.originZ+w.depth*.5f};
    m_yaw=0;
    m_pitch=-79;
    m_camera=m_pivot-forward()*(radius*2.52f);
    m_focusedPlacement.clear();
    changedCamera();
}
void Viewport::movePartitionCamera(QPointF from,QPointF to,double zoom) {
    if(!m_editor || m_editor->tool()!=7 || !std::isfinite(zoom) || height()<=0)return;
    const auto &w=m_editor->world();
    const float level=std::max(w.heights.baseHeight,w.seaLevel)+1.f;
    const auto f=forward(),r=right(),u=QVector3D::crossProduct(r,f);
    const float focal=height()*.5/std::tan(qDegreesToRadians(30.));
    const auto ray=[&](QPointF p) {
        return f+r*float((p.x()-width()*.5)/focal)-u*float((p.y()-height()*.5)/focal);
    };
    const auto a=ray(from),b=ray(to);
    const float above=m_camera.y()-level;
    if(above<=0 || a.y()>=-.015f || b.y()>=-.015f)return;
    const auto h=zoom==1. ? above : std::clamp(above/float(std::clamp(zoom,.2,5.)),8.f,100000.f);
    const auto delta=b*(h/b.y())-a*(above/a.y());
    if(!std::isfinite(delta.lengthSquared()) || (m_camera+delta).length()>1600000.f)return;
    m_camera+=delta;
    m_pivot+=delta;
    m_focusedPlacement.clear();
    changedCamera();
}
void Viewport::frameWorld() {
    m_focusedPlacement.clear();
    if (!m_editor)
        return;
    stopInput();
    const auto &w = m_editor->world();
    m_pivot = {float(w.originX + w.width / 2),
               float(w.height(w.originX + w.width / 2, w.originZ + w.depth / 2)),
               float(w.originZ + w.depth / 2)};
    const float aspect = float(std::max(1., width()) / std::max(1., height()));
    const float radius = std::hypot(float(w.width), float(w.depth)) * .5f + 192;
    const float halfAngle = std::atan(std::tan(qDegreesToRadians(30.f)) * std::min(1.f, aspect));
    const float distance = radius / std::sin(halfAngle) * 1.22f;
    m_camera = m_pivot + QVector3D(.3f, .85f, .45f).normalized() * distance;
    const auto f = (m_pivot - m_camera).normalized();
    m_yaw = qRadiansToDegrees(std::atan2(f.x(), -f.z()));
    m_pitch = qRadiansToDegrees(std::asin(f.y()));
    m_speed = std::clamp(float(std::max(w.width, w.depth)) * .25f, 35.f, 8000.f);
    changedCamera();
}
void Viewport::mouseDoubleClickEvent(QMouseEvent *e) {
    if (!m_builder && m_editor && !m_editor->inspectionOnly() && m_editor->tool() == -1 && e->button() == Qt::LeftButton &&
        e->modifiers() == Qt::NoModifier && width() > 0 && height() > 0) {
        auto p = viewProjection().inverted() * QVector4D(float(e->position().x() / width() * 2 - 1),
                                                         float(1 - e->position().y() / height() * 2), 1, 1);
        const auto hit = m_editor->pickWorld().raycast(m_camera, p.toVector3DAffine() - m_camera, 100000);
        if (hit.valid &&
            (!m_editor->previewContains(hit.x, hit.z) || (hit.position - m_camera).length() > 300)) {
            jumpTo(hit.x, hit.z);
            e->accept();
            return;
        }
    }
    QQuickRhiItem::mouseDoubleClickEvent(e);
}
void Viewport::focusTarget() {
    m_focusedPlacement.clear();
    m_velocity = {};
    if (!m_editor)
        return;
    const auto &w = m_editor->world();
    QVector3D center, span;
    const auto id = m_editor->selectedNode();
    for (const auto &p : w.creation.presets)
        if (p.id == id)
            for (const auto &a : w.creation.assets)
                if (a.id == p.assetId) {
                    span = {float(a.width), float(a.height), float(a.depth)};
                    center = p.position;
                    m_focusedPlacement = id;
                    // Fit the farthest corner even for a pivot at the tree root.
                    for (int k = 0; k < 3; ++k)
                        span[k] = 2 * std::max(std::abs(a.pivot[k]), std::abs(span[k] - a.pivot[k])) *
                                  std::abs(p.scale[k]);
                }
    for (const auto &v : w.creation.volumes)
        if (v.id == id) {
            center = (v.min + v.max) * .5f;
            span = v.max - v.min;
        }
    for(const auto &n:wb::resolvedWaterNodes(w.creation))if(n.id==id) {
        center={n.position.x()+.5f,float(wb::waterLevel(w,n)+1),n.position.z()+.5f};
        span={float(n.width),float(n.depth),float(n.width)};
    }
    for (const auto &n:w.creation.roadNodes)
        if (n.id==id) {
            center=roadAnchor(n);
            span={6,6,6};
        }
    for (const auto &t : w.heights.instances)
        if (t.id == id) {
            const auto bounds = t.bounds();
            center = {float(bounds.center().x()),
                      float(w.height(int(bounds.center().x()), int(bounds.center().y()))),
                      float(bounds.center().y())};
            span = {float(bounds.width()), float((t.high - t.low) * t.scaleY / 100.), float(bounds.height())};
        }
    if (!span.isNull()) {
        const float aspect = float(width() / std::max(1., height()));
        const float halfAngle = std::atan(.57735f * std::min(1.f, aspect));
        m_pivot = center;
        m_camera = center - forward() * std::max(4.f, span.length() * .55f / std::sin(halfAngle));
        changedCamera();
        return;
    }
    if (!m_builder && m_gesture == Gesture::Look && !m_hit.valid)
        pick(m_pointer);
    m_pivot = m_hit.valid ? m_hit.position : QVector3D(0, 20, 0);
    m_camera = m_pivot - forward() * (m_hit.valid ? 24.f : 150.f);
    changedCamera();
}
void Viewport::refreshNavigationBindings() {
    // Resolve preferences once. Raw packets and the per-frame flight loop must never read QSettings.
    if (m_gesture != Gesture::None || m_builderRightPending) stopInput();
    if(m_navigationSource) {
        m_mouseBindings=m_navigationSource->m_mouseBindings;
        m_flightKeys=m_navigationSource->m_flightKeys;
        return;
    }
    m_mouseBindings.clear();
    for (const auto &a : viewportInput::mouseActions) {
        const QString value = m_editor ? m_editor->shortcut(a.id) : QString(a.binding);
        if (!value.isEmpty()) m_mouseBindings.insert(value, a.gesture);
    }
    for (size_t i = 0; i < m_flightKeys.size(); ++i) {
        const auto &a = viewportInput::flightActions[i];
        m_flightKeys[i] = viewportInput::flightKey(m_editor ? m_editor->shortcut(a.id) : QString(a.binding));
    }
    emit navigationBindingsChanged();
}
Viewport::Gesture Viewport::navigationGesture(Qt::MouseButtons buttons, Qt::KeyboardModifiers mods) const {
    const auto exact = m_mouseBindings.value(viewportInput::mouseSequence(buttons, mods));
    if (exact != Gesture::None) return exact;
    // Holding the boost key before pressing the look button also starts flight.
    for (const auto &mod : viewportInput::modifiers)
        if (m_flightKeys[viewportInput::Fast] == mod.key && mods.testFlag(mod.flag) &&
            m_mouseBindings.value(viewportInput::mouseSequence(buttons, mods & ~mod.flag)) == Gesture::Look)
            return Gesture::Look;
    return Gesture::None;
}
bool Viewport::handlesNavigation(int buttons, int modifiers) const {
    return navigationGesture(Qt::MouseButtons::fromInt(buttons), Qt::KeyboardModifiers::fromInt(modifiers)) != Gesture::None;
}
void Viewport::updateNavigationModifiers(Qt::KeyboardModifiers mods) {
    if (m_gesture == Gesture::None || m_navigationModifiers == mods) return;
    m_navigationModifiers = mods;
    // The cursor orbit/pan pair shares one pivot, so swapping mid-drag is continuous.
    // Other gestures are latched until mouse-up, including when Alt is released first.
    if (m_gesture == Gesture::OrbitCursor || m_gesture == Gesture::Pan) {
        const auto next = navigationGesture(m_buttons, mods);
        if (next == Gesture::OrbitCursor || next == Gesture::Pan) m_gesture = next;
    }
}
void Viewport::startNavigation(Gesture gesture, QPointF global, Qt::KeyboardModifiers mods) {
    const bool wasNavigating = m_gesture != Gesture::None;
    m_gesture = gesture;
    m_navigationModifiers = mods;
    m_keys.clear();
    m_velocity = {};
    if (gesture == Gesture::Look)
        for (const auto &mod : viewportInput::modifiers)
            if (m_flightKeys[viewportInput::Fast] == mod.key && mods.testFlag(mod.flag))
                m_keys.insert(mod.key);
    if (m_sculpting && m_editor) m_editor->endStroke(true);
    m_sculpting = m_selecting = false;
    if (!m_focusedPlacement.isEmpty() && m_editor &&
        (m_editor->selectedNode() != m_focusedPlacement ||
         QVector3D::dotProduct(m_pivot - m_camera, forward()) <= .01f))
        m_focusedPlacement.clear();
    const bool cursorPivot = gesture == Gesture::OrbitCursor || gesture == Gesture::Pan;
    if (cursorPivot && !wasNavigating) m_focusedPlacement.clear();
    if (cursorPivot && m_hit.valid && !wasNavigating) {
        m_pivot = m_hit.position;
    } else if (!wasNavigating && m_editor && m_focusedPlacement.isEmpty()) {
        // Freeze the view-axis pivot for a center orbit, independent of the press position.
        const auto direction = forward();
        const auto centerHit = m_editor->pickWorld().raycast(m_camera, direction, 100000);
        float depth = centerHit.valid ? QVector3D::dotProduct(centerHit.position - m_camera, direction)
                                      : QVector3D::dotProduct(m_pivot - m_camera, direction);
        if (depth <= .01f) depth = 100.f;
        m_pivot = m_camera + direction * depth;
    }
    m_anchorGlobal = global;
    setCursor(QCursor(Qt::BlankCursor));
    beginRawInput();
}
void Viewport::mousePressEvent(QMouseEvent *e) {
    m_toolCycleActive = false;
    if (m_volumeEdit) finishVolumeEdit(true);
    forceActiveFocus();
    const auto gesture = navigationGesture(e->buttons(), e->modifiers());
    m_instanceMenuPending = !m_builder && m_editor && !m_editor->inspectionOnly() &&
        m_editor->tool()==-1 && !m_gizmoDragging && m_gesture==Gesture::None &&
        e->buttons()==Qt::RightButton && e->modifiers()==Qt::NoModifier &&
        (m_editor->placementAsset().isEmpty() || m_editor->placementAsset()=="@road" ||
         m_editor->placementAsset()=="@water");
    m_instanceMenuStart=e->position();
    m_instanceMenuTravel=0;
    const bool blockClick = m_builder && m_builder->tool() == "block" && e->buttons() == Qt::RightButton &&
                            !(e->modifiers() & Qt::AltModifier);
    if (blockClick) {
        m_builderRightGesture = gesture;
        m_navigationModifiers = e->modifiers();
    } else if (m_builderRightPending) {
        m_builderRightPending = false;
        m_builderRightTimer.stop();
    }
    if (m_builder && (gesture == Gesture::None || blockClick) && builderPress(e)) {
        e->accept();
        return;
    }
    // The badge is a screen-space target, independent of geometry ray hits.
    // Shift on a polygon handle still removes that vertex when no badge is hit.
    if (!m_builder && m_editor && m_editor->tool()==-1 && !m_editor->inspectionOnly() &&
        gesture==Gesture::None && m_gesture==Gesture::None && e->buttons()==Qt::LeftButton &&
        e->modifiers()==Qt::ShiftModifier && (m_editor->placementAsset().isEmpty() ||
        m_editor->placementAsset()=="@water" || m_editor->placementAsset()=="@road")) {
        const auto id=instanceBadgeAt(e->position());
        if (!id.isEmpty()) {
            m_editor->selectSceneNode(id,true);
            if(m_editor->hasMultipleSelection()) setGizmoMode(0);
            emit cameraChanged();
            e->accept();
            return;
        }
    }
    const bool duplicate = e->modifiers().testFlag(Qt::AltModifier);
    if (gesture == Gesture::None && e->buttons() == Qt::LeftButton &&
        (e->modifiers() == Qt::NoModifier || e->modifiers() == Qt::ShiftModifier) &&
        beginVolumeEdit(e->position(), e->modifiers().testFlag(Qt::ShiftModifier))) {
        e->accept();
        return;
    }
    if ((gesture == Gesture::None || duplicate) && e->buttons() == Qt::LeftButton &&
        !(e->modifiers() & ~(Qt::ControlModifier | Qt::AltModifier)) &&
        pressGizmo(e->position(), duplicate)) {
        e->accept();
        return;
    }
    m_buttons = e->buttons();
    m_reverse = e->modifiers().testFlag(Qt::ShiftModifier);
    m_pointer = e->position();
    pick(m_pointer);
    if (gesture != Gesture::None) {
        startNavigation(gesture, e->globalPosition(), e->modifiers());
    } else if (m_gesture != Gesture::None || duplicate || m_builder || m_buttons != Qt::LeftButton) {
        // An unbound navigation chord must never fall through to terrain editing.
        e->accept();
        return;
    } else if (e->button() == Qt::LeftButton && m_editor && !m_editor->placementAsset().isEmpty() && m_editor->placementAsset()!="@water" && m_editor->placementAsset()!="@road" &&
               m_hit.valid) {
        m_editor->placeAt(m_hit.x, m_hit.y, m_hit.z);
    } else if (e->button() == Qt::LeftButton && m_editor && m_editor->tool() == 6 && m_hit.valid) {
        m_selecting = true;
        m_selectionStart = {m_hit.x, m_hit.z};
        m_editor->setSelection(m_hit.x, m_hit.z, m_hit.x, m_hit.z);
    } else if (e->button() == Qt::LeftButton && m_editor && m_hit.valid && m_editor->tool() >= 0 &&
               m_editor->tool() <= 5 && !m_editor->paintBlocked()) {
        if (m_releasePending)
            m_editor->endStroke(true);
        m_sculpting = true;
        m_strokeAnchor = m_hit;
        m_strokeTravel = 0;
        m_editor->beginStroke();
        m_editor->stamp(m_hit, m_reverse);
        m_stampClock.restart();
    } else if (e->button() == Qt::LeftButton && m_editor && m_editor->tool() == -1 &&
               !m_editor->inspectionOnly() && (m_editor->placementAsset().isEmpty() || m_editor->placementAsset()=="@water" || m_editor->placementAsset()=="@road")) {
        auto target=pickCreation(e->position());
        if(target.isEmpty() && m_hit.valid && m_editor->placementAsset().isEmpty() && !m_reverse) {
            const auto &w=m_editor->world();
            if(m_hit.block==wb::Water && m_hit.y==w.seaLevel && !w.channel(w.column(m_hit.x,m_hit.z)))
                target="scene-sea";
            else if(m_hit.block!=wb::Water && m_hit.y==w.brushHeight(m_hit.x,m_hit.z))
                target="terrain-foundation";
            if(!target.isEmpty()) setGizmoMode(0);
        }
        m_editor->selectSceneNode(target, e->modifiers().testFlag(Qt::ShiftModifier));
        if(m_editor->hasMultipleSelection()) setGizmoMode(0);
        emit cameraChanged();
    }
    e->accept();
}
void Viewport::mouseReleaseEvent(QMouseEvent *e) {
    if (m_volumeEdit && e->button() == Qt::LeftButton) {
        moveVolumeEdit(e->position());
        finishVolumeEdit(false);
        e->accept();
        return;
    }
    if (m_builderRightPending && e->button() == Qt::RightButton) {
        m_builderRightPending = false;
        m_builderRightTimer.stop();
        // A busy GUI may deliver release before the long-press timer.
        if (m_builder && m_builder->tool() == "block" && m_builder->assetId() == m_builderRightAsset &&
            m_builderRightElapsed.elapsed() < m_builderRightTimer.interval() &&
            QLineF(e->position(), m_builderRightStart).length() < 6)
            builderClick(e->position(), e->button(), e->modifiers());
        e->accept();
        return;
    }
    if (!m_strokeMode.isEmpty() && e->button() == Qt::LeftButton) {
        sampleSculpt(e->position());
        finishSculpt(false);
        e->accept();
        return;
    }
    if (m_builderHandleDrag && e->button() == Qt::LeftButton) {
        moveBuilderHandle(e->position(), e->modifiers().testFlag(Qt::ShiftModifier));
        finishBuilderHandle();
        e->accept();
        return;
    }
    if (m_builderBox && e->button() == Qt::LeftButton) {
        m_builderBoxEnd = e->position();
        if (m_builderVolumeBox)
            m_builderBoxTo = builderBoxPoint(e->position());
        finishBuilderBox();
        e->accept();
        return;
    }
    if (m_gizmoDragging && e->button() == Qt::LeftButton) {
        if (m_duplicateDrag || m_groupMove) moveGizmo(e->position());
        finishGizmo();
        e->accept();
        return;
    }
    const bool requestMenu=m_instanceMenuPending && e->button()==Qt::RightButton &&
        e->buttons()==Qt::NoButton && e->modifiers()==Qt::NoModifier &&
        QLineF(e->position(),m_instanceMenuStart).length()<4 && m_keys.isEmpty();
    m_instanceMenuPending=false;
    m_buttons = e->buttons();
    if (e->button() == Qt::LeftButton && m_selecting) {
        m_selecting = false;
        // A fast release can arrive beyond the last delivered mouse move.
        // Keep the previous valid selection if the pointer left the ground.
        if (m_editor && m_editor->tool() == 6 && m_pointer != e->position()) {
            pick(e->position());
            if (m_hit.valid)
                m_editor->setSelection(m_selectionStart.x(), m_selectionStart.y(), m_hit.x, m_hit.z);
        }
    }
    if (e->button() == Qt::LeftButton && m_sculpting) {
        if (m_editor) {
            pick(e->position());
            paintTo(m_hit, true);
            m_releasePending = true;
            drainPaint();
        }
    }
    if (m_gesture != Gesture::None && m_buttons != Qt::NoButton) {
        const auto remaining = navigationGesture(m_buttons, e->modifiers());
        if (remaining != Gesture::None) {
            startNavigation(remaining, e->globalPosition(), e->modifiers());
            e->accept();
            return;
        }
    }
    if (m_buttons == Qt::NoButton || m_gesture != Gesture::None) {
        const bool wasLooking = m_gesture == Gesture::Look;
        m_gesture = Gesture::None;
        if (!m_builder && (wasLooking || m_orbitFramePending || m_orbitSettle.isActive())) {
            m_orbitFramePending=false;
            m_orbitSettle.stop();
            updatePreviewDetail();
            pick(e->position());
        }
        m_velocity = {};
        endRawInput();
        unsetCursor();
        m_keys.clear();
    }
    if (requestMenu && m_editor && !m_editor->commandBusy() && !m_editor->exportBusy()) {
        const auto pos=m_instanceMenuStart;
        auto id=instanceBadgeAt(pos);
        if (id.isEmpty()) {
            pick(pos);
            id=pickCreation(pos);
        }
        if (!id.isEmpty()) {
            if (!m_editor->selectedNodes().contains(id)) m_editor->selectSceneNode(id,false);
            if (m_editor->selectedNodes().contains(id)) emit instanceMenuRequested(id,pos);
        }
    }
    e->accept();
}
void Viewport::mouseMoveEvent(QMouseEvent *e) {
    if (m_instanceMenuPending && QLineF(e->position(),m_instanceMenuStart).length()>=4)
        m_instanceMenuPending=false;
    if (m_volumeEdit) {
        moveVolumeEdit(e->position());
        e->accept();
        return;
    }
    if (m_builderRightPending) {
        if (QLineF(e->position(), m_builderRightStart).length() >= 6)
            beginBuilderNavigation();
        else {
            e->accept();
            return;
        }
    }
    if (!m_strokeMode.isEmpty()) {
        sampleSculpt(e->position());
        e->accept();
        return;
    }
    if (m_builderHandleDrag) {
        moveBuilderHandle(e->position(), e->modifiers().testFlag(Qt::ShiftModifier));
        e->accept();
        return;
    }
    if (m_builderHeightStage && m_builder && m_builder->drawing() && m_gesture == Gesture::None) {
        updateBuilderHeight(e->position());
        e->accept();
        return;
    }
    if (!m_gizmoDragging && m_builder && m_builder->tool() == "block" && !m_builder->drawing() &&
        m_gesture == Gesture::None) {
        updateBuilderHover(e->position());
        e->accept();
        return;
    }
    if (m_builderBox) {
        m_builderBoxEnd = e->position();
        if (m_builderVolumeBox)
            m_builderBoxTo = builderBoxPoint(e->position());
        emit cameraChanged();
        e->accept();
        return;
    }
    if (m_builder && m_builder->drawing() && m_gesture == Gesture::None) {
        m_builder->constrainDraw(e->modifiers().testFlag(Qt::ShiftModifier));
        auto point = builderPoint(e->position(), true, true);
        if (std::isfinite(point.x()))
            m_builder->drawMove(point);
        e->accept();
        return;
    }
    if (m_gizmoDragging) {
        moveGizmo(e->position());
        e->accept();
        return;
    }
    m_reverse = e->modifiers().testFlag(Qt::ShiftModifier);
    if (m_gesture != Gesture::None) {
        updateNavigationModifiers(e->modifiers());
        if (m_rawActive) {
            e->accept();
            return;
        }
        const QPointF delta = e->globalPosition() - m_anchorGlobal;
        m_anchorGlobal = e->globalPosition();
        navigate(float(delta.x()), float(delta.y()));
    } else {
        pick(e->position());
        if (m_selecting && m_hit.valid && m_editor)
            m_editor->setSelection(m_selectionStart.x(), m_selectionStart.y(), m_hit.x, m_hit.z);
        if (m_sculpting && !m_releasePending && m_editor)
            paintTo(m_hit);
    }
    e->accept();
}
void Viewport::wheelEvent(QWheelEvent *e) {
    m_instanceMenuPending=false;
    if (m_volumeEdit) {
        e->accept();
        return;
    }
    const float steps = e->angleDelta().y() / 120.f;
    if (m_builder && m_builder->tool() == "sculpt" && m_buttons == Qt::NoButton &&
        (e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))) {
        const bool strength = e->modifiers().testFlag(Qt::ShiftModifier);
        const auto key = strength ? "brushStrength" : "brushRadius";
        m_builder->setOption(
            key, std::clamp(m_builder->options()[key].toInt() + qRound(steps * (strength ? 5 : 1)), 1,
                            strength ? 100 : 16));
        updateBuilderHover(e->position());
        e->accept();
        return;
    }
    if (m_gesture == Gesture::Look)
        m_speed = std::clamp(m_speed * std::pow(1.25f, steps), 1.f, 8000.f);
    else
        m_camera += forward() * steps * std::max(1.f, m_speed * .15f);
    changedCamera();
    e->accept();
}
void Viewport::hoverMoveEvent(QHoverEvent *e) {
    if (m_builderHeightStage && m_builder && m_builder->drawing() && m_gesture == Gesture::None) {
        updateBuilderHeight(e->position());
        return;
    }
    if (m_builder && m_builder->drawing() && m_buttons == Qt::NoButton) {
        m_builder->constrainDraw(e->modifiers().testFlag(Qt::ShiftModifier));
        auto p = builderPoint(e->position(), true, true);
        if (std::isfinite(p.x()))
            m_builder->drawMove(p);
        return;
    }
    updateBuilderHover(e->position());
    if (m_buttons == Qt::NoButton) {
        m_gizmoHover = hitGizmo(e->position(), gizmoHandles());
        if (!m_builder && m_editor && m_editor->tool()==-1 && !m_editor->terrainEditing() &&
            m_gizmoHover<0 && !instanceBadgeAt(e->position()).isEmpty())
            setCursor(Qt::PointingHandCursor);
        else if (!m_builder && cursor().shape()==Qt::PointingHandCursor)
            unsetCursor();
        pick(e->position());
    }
}
void Viewport::hoverLeaveEvent(QHoverEvent *) {
    m_builderPointerInside = false;
    m_builderHoverValid = m_builderEraseValid = m_builderFaceValid = false;
    if (m_buttons == Qt::NoButton) {
        m_hit = {};
        if (cursor().shape()==Qt::PointingHandCursor) unsetCursor();
        m_gizmoHover = -1;
        update();
        emit cameraChanged();
    }
}
bool Viewport::flightKeyEvent(const QKeyEvent *event) const {
    if (m_gesture != Gesture::Look && !(m_builderRightPending && m_builderRightGesture == Gesture::Look))
        return false;
    return event->key() && std::find(m_flightKeys.begin(), m_flightKeys.end(), event->key()) != m_flightKeys.end();
}
bool Viewport::event(QEvent *event) {
    if (event->type() == QEvent::ShortcutOverride) {
        auto key = static_cast<QKeyEvent *>(event);
        if (flightKeyEvent(key) || (m_builder && m_editor && matchesShortcut(key, m_editor->shortcut("clearSelection")))) {
            event->accept();
            return true;
        }
    }
    return QQuickRhiItem::event(event);
}
void Viewport::clearBuilderSelection() {
    m_builderRightPending = false;
    m_builderRightTimer.stop();
    if (!m_builder)
        return;
    finishBuilderHandle(true);
    m_builderHeightStage = false;
    finishBuilderBox(true);
    if (m_gizmoDragging)
        finishGizmo(true);
    m_builder->drawEnd(true);
    m_builder->endGesture(true);
    m_builder->clearSelectionBoxes();
}
void Viewport::keyPressEvent(QKeyEvent *e) {
    m_instanceMenuPending=false;
    if (m_volumeEdit && m_editor) {
        if (e->key() == Qt::Key_Escape || matchesShortcut(e, m_editor->shortcut("cancelSelection")))
            finishVolumeEdit(true);
        e->accept();
        return;
    }
    if (!m_editor) {
        e->ignore();
        return;
    }
    // A held look gesture owns its movement keys before tool or application shortcuts.
    if (flightKeyEvent(e)) {
        if (m_builderRightPending) beginBuilderNavigation();
        if (m_gesture == Gesture::Look && !e->isAutoRepeat()) {
            if (m_keys.isEmpty() && m_velocity.isNull()) m_elapsed.restart();
            m_keys.insert(e->key());
            update();
        }
        e->accept();
        return;
    }
    for (const auto &mod : viewportInput::modifiers)
        if (mod.key == e->key()) updateNavigationModifiers(e->modifiers() | mod.flag);
    if (m_gesture != Gesture::None) {
        if (matchesShortcut(e, m_editor->shortcut("cancelSelection"))) stopInput();
        e->accept();
        return;
    }
    if (matchesShortcut(e, m_editor->shortcut("resetCamera"))) {
        resetCamera();
        e->accept();
        return;
    }
    if (!m_builder && matchesShortcut(e, m_editor->shortcut("frameWorld"))) {
        frameWorld();
        e->accept();
        return;
    }
    if (m_builder) {
        if (m_builder->tool() == "sculpt" && (matchesShortcut(e, m_editor->shortcut("brushSmaller")) ||
                                              matchesShortcut(e, m_editor->shortcut("brushLarger")))) {
            const int step = matchesShortcut(e, m_editor->shortcut("brushSmaller")) ? -1 : 1;
            m_builder->setOption("brushRadius",
                                 std::clamp(m_builder->options()["brushRadius"].toInt() + step, 1, 16));
            updateBuilderHover(m_pointer);
            e->accept();
            return;
        }
        if (matchesShortcut(e, m_editor->shortcut("cancelSelection"))) {
            if (m_dropShape) {
                dropShape({}, {});
                e->accept();
                return;
            }
            if (auxiliaryGizmo() && gizmoMode() >= 0)
                setGizmoMode(-1);
            finishSculpt(true);
            m_builderRightPending = false;
            m_builderRightTimer.stop();
            finishBuilderHandle(true);
            m_builderHeightStage = false;
            finishBuilderBox(true);
            if (m_gizmoDragging)
                finishGizmo(true);
            m_builder->drawEnd(true);
            m_builder->endGesture(true);
            e->accept();
            return;
        }
        if (matchesShortcut(e, m_editor->shortcut("undo"))) {
            m_builder->undo();
            e->accept();
            return;
        }
        if (matchesShortcut(e, m_editor->shortcut("redo")) || matchesShortcut(e, m_editor->shortcut("redoAlternate"))) {
            m_builder->redo();
            e->accept();
            return;
        }
        if (matchesShortcut(e, m_editor->shortcut("clearSelection"))) {
            clearBuilderSelection();
            e->accept();
            return;
        }
        if (e->key() == Qt::Key_P && !e->modifiers()) {
            m_builder->setTool(m_builder->tool() == "pivot" ? "select" : "pivot");
            setGizmoMode(0);
            e->accept();
            return;
        }
        if (e->key() == Qt::Key_O && !e->modifiers()) {
            m_builder->setTool(m_builder->tool() == "opening" ? "select" : "opening");
            e->accept();
            return;
        }
        if (e->key() == Qt::Key_Q && !e->modifiers() && auxiliaryGizmo()) {
            setGizmoMode(-1);
            e->accept();
            return;
        }
        const bool translate = matchesShortcut(e, m_editor->shortcut("translateGizmo"));
        const bool rotate = matchesShortcut(e, m_editor->shortcut("rotateGizmo"));
        if (translate || rotate || matchesShortcut(e, m_editor->shortcut("scaleGizmo"))) {
            setGizmoMode(translate ? 0 : rotate ? 1 : 2);
            e->accept();
            return;
        }
        if (matchesShortcut(e, m_editor->shortcut("deleteTerrain"))) {
            m_builder->command("remove");
            e->accept();
            return;
        }
        if (matchesShortcut(e, m_editor->shortcut("focus"))) {
            resetCamera();
            e->accept();
            return;
        }
        e->ignore();
        return;
    }
    const bool cycleTool = matchesShortcut(e, m_editor->shortcut("toolCycle"));
    if (!cycleTool)
        m_toolCycleActive = false;
    if (m_buttons == Qt::NoButton && !m_editor->commandBusy() && !m_editor->exportBusy()) {
        if (cycleTool) {
            if (!e->isAutoRepeat() || !m_toolCycleClock.isValid() || m_toolCycleClock.elapsed() >= 220) {
                const bool consecutive = m_toolCycleActive && m_toolCycleLast == m_editor->tool() &&
                                         m_toolCycleClock.elapsed() < 1500;
                m_editor->setTool(consecutive ? (m_editor->tool() == 6   ? -1
                                                 : m_editor->tool() == 1 ? 4
                                                                         : m_editor->tool() + 1)
                                              : 0);
                m_toolCycleLast = m_editor->tool();
                m_toolCycleActive = true;
                m_toolCycleClock.restart();
            }
            e->accept();
            return;
        }
        const std::array<QString, 7> actions{"toolNavigate", "toolFlatten", "toolCarve", "toolFill",
                                             "toolPaint",    "toolSmooth",  "toolSelect"};
        for (int i = 0; i < int(actions.size()); ++i) {
            if (i != 2 && i != 3 && matchesShortcut(e, m_editor->shortcut(actions[i]))) {
                // Shared smooth/scale key belongs to the gizmo only in object selection mode.
                if (i == 5 && m_editor->tool() == -1 && matchesShortcut(e, m_editor->shortcut("scaleGizmo")) &&
                    (m_editor->terrainDetails()["valid"].toBool() || m_editor->creationDetails()["valid"].toBool())) {
                    setGizmoMode(2);
                    e->accept();
                    return;
                }
                if (i==0 && (m_editor->placementAsset()=="@water" || m_editor->placementAsset()=="@road"))
                    m_editor->beginPlacement("");
                else
                    m_editor->setTool(i == 0 ? -1 : i);
                e->accept();
                return;
            }
        }
    }
    if (m_editor->tool()<7 && matchesShortcut(e, m_editor->shortcut("deleteTerrain")) && !m_editor->commandBusy() &&
        !m_editor->exportBusy() && m_editor->selectedNodes().size() == 1 &&
        (m_editor->terrainDetails()["valid"].toBool() || m_editor->creationDetails()["valid"].toBool() ||
         m_editor->world().heights.layerIndex(m_editor->selectedNode()) > 0)) {
        m_editor->deleteSceneNode();
        e->accept();
        return;
    }
    if (matchesShortcut(e, m_editor->shortcut("cancelSelection"))) {
        if (m_editor->tool()>=7 && !m_builder) {
            m_editor->setTool(-1);
            e->accept();
            return;
        }
        if (m_editor->seaLevelEditing()) {
            m_editor->cancelSeaLevelEdit();
            e->accept();
            return;
        }
        if (!m_gizmoDragging && m_editor->placementAsset().isEmpty() && !m_sculpting)
            m_editor->setSelectedNode({});
        m_editor->beginPlacement("");
        m_editor->endCreationTransform(true);
        if (m_gizmoDragging)
            finishGizmo(true);
        stopInput();
        e->accept();
        return;
    }
    if (matchesShortcut(e, m_editor->shortcut("focus"))) {
        focusTarget();
        e->accept();
        return;
    }
    if (matchesShortcut(e, m_editor->shortcut("brushSmaller"))) {
        m_editor->setRadius(m_editor->radius() - 1);
        e->accept();
        return;
    }
    if (matchesShortcut(e, m_editor->shortcut("brushLarger"))) {
        m_editor->setRadius(m_editor->radius() + 1);
        e->accept();
        return;
    }
    if ((m_editor->terrainDetails()["valid"].toBool() || m_editor->creationDetails()["valid"].toBool()) &&
        (matchesShortcut(e, m_editor->shortcut("translateGizmo")) ||
         matchesShortcut(e, m_editor->shortcut("rotateGizmo")) ||
         matchesShortcut(e, m_editor->shortcut("scaleGizmo")))) {
        setGizmoMode(matchesShortcut(e, m_editor->shortcut("translateGizmo")) ? 0
                     : matchesShortcut(e, m_editor->shortcut("rotateGizmo"))  ? 1
                                                                              : 2);
        m_editor->setTool(-1);
        e->accept();
        return;
    }
    if (e->key() == Qt::Key_Shift)
        m_reverse = true;
    e->ignore();
}
void Viewport::keyReleaseEvent(QKeyEvent *e) {
    if (!e->isAutoRepeat()) {
        m_keys.remove(e->key());
        for (const auto &mod : viewportInput::modifiers)
            if (mod.key == e->key()) updateNavigationModifiers(e->modifiers() & ~mod.flag);
    }
    if (e->key() == Qt::Key_Shift)
        m_reverse = false;
    e->accept();
}
void Viewport::stopInput() {
    m_instanceMenuPending=false;
    if (m_volumeEdit) finishVolumeEdit(true);
    finishSculpt(true);
    m_builderRightPending = false;
    m_builderRightTimer.stop();
    finishBuilderHandle(true);
    m_builderHeightStage = false;
    finishBuilderBox(true);
    if (m_builder && m_builder->drawing())
        m_builder->drawEnd(true);
    finishGizmo(m_duplicateDrag || m_groupMove);
    m_velocity = {};
    endRawInput();
    m_keys.clear();
    m_buttons = Qt::NoButton;
    if (m_orbitFramePending) {
        m_orbitFramePending=false;
        emit cameraChanged();
    }
    m_gesture = Gesture::None;
    m_selecting = false;
    if (m_sculpting && m_editor)
        m_editor->endStroke(true);
    m_sculpting = false;
    unsetCursor();
}
void Viewport::focusOutEvent(QFocusEvent *e) {
    m_toolCycleActive = false;
    stopInput();
    QQuickRhiItem::focusOutEvent(e);
}
void Viewport::mouseUngrabEvent() {
    // Releasing between the three clicks ends the mouse grab, not the drawing transaction.
    if (m_builder && m_builder->drawing() && m_buttons == Qt::NoButton)
        return;
    if (m_releasePending)
        return; // Normal release must not synchronously flush the remaining queue.
    stopInput();
}
// Run on the GUI thread just before Qt Quick synchronizes the scene graph.
// Integrate once per displayed frame and publish one projection for all mouse
// packets and keyboard movement, even on screens faster than the brush timer.
void Viewport::advanceNavigation() {
    if (!m_orbitFramePending && m_keys.isEmpty() && m_velocity.isNull())
        return;
    if (!hasActiveFocus() || !window() || !window()->isActive()) {
        stopInput();
        return;
    }
    if (m_gesture == Gesture::Look) {
        const float dt = std::min(.05f, float(m_elapsed.nsecsElapsed()) * 1e-9f);
        m_elapsed.restart();
        QVector3D move;
        if (m_keys.contains(m_flightKeys[viewportInput::Forward]))
            move += forward();
        if (m_keys.contains(m_flightKeys[viewportInput::Backward]))
            move -= forward();
        if (m_keys.contains(m_flightKeys[viewportInput::Right]))
            move += right();
        if (m_keys.contains(m_flightKeys[viewportInput::Left]))
            move -= right();
        if (m_keys.contains(m_flightKeys[viewportInput::Up]))
            move += QVector3D(0, 1, 0);
        if (m_keys.contains(m_flightKeys[viewportInput::Down]))
            move -= QVector3D(0, 1, 0);
        const auto target = move.normalized() * m_speed * (m_keys.contains(m_flightKeys[viewportInput::Fast]) ? 3.f : 1.f);
        QVector3D displacement;
        if (flightInertia()) {
            // Exact integration of exponential acceleration/braking, independent of tick rate.
            const float tau = move.isNull() ? .09f : .12f;
            const float decay = std::exp(-dt / tau);
            displacement = target * dt + (m_velocity - target) * (tau * (1 - decay));
            m_velocity = target + (m_velocity - target) * decay;
            if (move.isNull() && m_velocity.lengthSquared() < .0001f)
                m_velocity = {};
        } else {
            m_velocity = target;
            displacement = target * dt;
        }
        if (!displacement.isNull()) {
            m_focusedPlacement.clear();
            m_camera += displacement;
            m_orbitSettle.stop();
            updatePreviewDetail();
            m_orbitFramePending = true;
        }
    } else
        m_velocity = {};
    if (m_orbitFramePending) {
        m_orbitFramePending = false;
        noteMotion();
        // During held free look the pointer is hidden and cannot place or
        // select. A horizon ray can otherwise cross thousands of columns.
        // Leave hover, scripted cameras, brush tools and the builder exact.
        if (m_gesture == Gesture::Look && !m_builder && !m_sculpting && !m_selecting &&
            m_editor && (m_editor->tool() == -1 || m_editor->tool() >= 7)) {
            m_hit = {};
            m_metrics->pickMicros = 0;
            update();
            emit cameraChanged();
        } else {
            pick(m_pointer);
        }
    }
    // Keep the next frame scheduled while flying or braking on a static scene.
    if (!m_velocity.isNull())
        window()->update();
}

void Viewport::tick() {
    const int status = m_metrics->rendererStatus.load();
    if (m_rendererStatus != status) {
        m_rendererStatus = status;
        emit rendererStatusChanged();
    }
    if (m_ghostUntilRevision && m_metrics->renderedSourceRevision.load() >= m_ghostUntilRevision)
        clearAssetPreview();
    // Animate shader normals without dirtying the world or rebuilding geometry.
    if (m_editor && isVisible() && window() && window()->isVisible() && window()->isActive() &&
        window()->visibility() != QWindow::Minimized && m_editor->scene()->waterVertices &&
        m_metrics->visibleWater && m_editor->world().environment.water &&
        m_editor->world().environment.waterWaves && m_editor->world().environment.waveStrength > 0)
        update();
    if (!hasActiveFocus() || !window() || !window()->isActive()) {
        if (m_buttons != Qt::NoButton)
            stopInput();
        return;
    }
    if (!m_strokeMode.isEmpty() && m_sculptClock.elapsed() / SculptInterval > m_sculptPulse)
        sampleSculpt(m_sculptPointer);
    drainPaint();
    if (m_sculpting && !m_releasePending && m_paintQueue.empty() && m_editor &&
        m_stampClock.elapsed() > 100) {
        pick(m_pointer);
        if (m_hit.valid)
            m_paintQueue.emplace_back(m_hit, m_reverse);
        drainPaint();
        m_stampClock.restart();
    }
}

Viewport::~Viewport() {
    m_buildingWatcher.waitForFinished();
    m_builderSelectionWatcher.waitForFinished();
    m_ghostWatcher.waitForFinished();
    m_proxyWatcher.waitForFinished();
    endRawInput();
    QCoreApplication::instance()->removeNativeEventFilter(this);
}
void Viewport::setNavigationSource(Viewport *source) {
    if (source == this || source == m_navigationSource || (source && source->navigationSource()))
        return;
    if (m_navigationSource)
        disconnect(m_navigationSource, &Viewport::navigationSettingsChanged, this, &Viewport::navigationSettingsChanged);
    if (m_navigationSource)
        disconnect(m_navigationSource, &Viewport::navigationBindingsChanged, this, &Viewport::refreshNavigationBindings);
    m_navigationSource = source;
    if (source)
        connect(source, &Viewport::navigationBindingsChanged, this, &Viewport::refreshNavigationBindings);
    refreshNavigationBindings();
    if (source)
        connect(source, &Viewport::navigationSettingsChanged, this, &Viewport::navigationSettingsChanged);
    emit navigationSourceChanged();
    emit navigationSettingsChanged();
}
void Viewport::setRawInput(bool value) {
    if (m_navigationSource)
        return m_navigationSource->setRawInput(value);
    stopInput();
    m_rawInput = value;
    QSettings().setValue("input/raw", value);
    emit navigationSettingsChanged();
}
void Viewport::setSensitivity(double value) {
    if (m_navigationSource)
        return m_navigationSource->setSensitivity(value);
    if (!std::isfinite(value))
        return;
    m_sensitivity = std::clamp(value, .01, 1.0);
    QSettings().setValue("input/sensitivity", m_sensitivity);
    emit navigationSettingsChanged();
}
void Viewport::setFlightInertia(bool value) {
    if (m_navigationSource)
        return m_navigationSource->setFlightInertia(value);
    m_flightInertia = value;
    m_velocity = {};
    QSettings().setValue("input/flightInertia", value);
    emit navigationSettingsChanged();
}
void Viewport::beginRawInput() {
#ifdef Q_OS_WIN
    if (!rawInput() || m_rawActive || !window())
        return;
    RAWINPUTDEVICE device{1, 2, 0, reinterpret_cast<HWND>(window()->winId())};
    if (!RegisterRawInputDevices(&device, 1, sizeof(device)))
        return;
    POINT p;
    GetCursorPos(&p);
    RECT clip{p.x, p.y, p.x + 1, p.y + 1};
    if (!ClipCursor(&clip)) {
        RAWINPUTDEVICE remove{1, 2, RIDEV_REMOVE, nullptr};
        RegisterRawInputDevices(&remove, 1, sizeof(remove));
        return;
    }
    m_rawActive = true;
    emit cameraChanged();
#endif
}
void Viewport::endRawInput() {
#ifdef Q_OS_WIN
    if (m_rawActive) {
        ClipCursor(nullptr);
        RAWINPUTDEVICE device{1, 2, RIDEV_REMOVE, nullptr};
        RegisterRawInputDevices(&device, 1, sizeof(device));
    }
#endif
    if (m_rawActive) {
        m_rawActive = false;
        emit cameraChanged();
    }
}
bool Viewport::nativeEventFilter(const QByteArray &, void *message, qintptr *) {
#ifdef Q_OS_WIN
    auto *msg = static_cast<MSG *>(message);
    if (m_rawActive && msg->message == WM_INPUT && hasActiveFocus() && window() && window()->isActive()) {
        RAWINPUT raw{};
        UINT size = sizeof(raw);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(msg->lParam), RID_INPUT, &raw, &size,
                            sizeof(RAWINPUTHEADER)) != UINT(-1) &&
            raw.header.dwType == RIM_TYPEMOUSE) {
            if (!(raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
                ++m_rawPackets;
                navigate(float(raw.data.mouse.lLastX), float(raw.data.mouse.lLastY));
            }
        }
    }
#else
    Q_UNUSED(message);
#endif
    return false;
}
void Viewport::navigate(float dx, float dy) {
    if (!std::isfinite(dx) || !std::isfinite(dy) || (dx == 0 && dy == 0))
        return;
    const float radius = std::max(.01f, (m_camera - m_pivot).length());
    const float distance = std::max(5.f, radius), scale = float(sensitivity() / .2);
    if (m_gesture == Gesture::None) return;
    // Raw mode pins the Windows cursor. Accumulate travel as well as the Qt cursor delta.
    if (m_instanceMenuPending && (m_instanceMenuTravel+=std::hypot(dx,dy))>=4.f)
        m_instanceMenuPending=false;
    if (m_gesture == Gesture::Pan) {
        QVector3D move = (-right() * dx + QVector3D(0, 1, 0) * dy) * (distance * .0015f * scale);
        m_focusedPlacement.clear();
        m_camera += move;
        m_pivot += move;
    } else if (m_gesture == Gesture::OrbitCursor) {
        // Rotate the camera offset with the view so an off-center hit stays under the cursor.
        const float yawDelta = dx * float(sensitivity());
        const float pitch = std::clamp(m_pitch - dy * float(sensitivity()), -89.f, 89.f);
        const auto rotation = QQuaternion::fromAxisAndAngle(0, 1, 0, -yawDelta) *
                              QQuaternion::fromAxisAndAngle(right(), pitch - m_pitch);
        m_camera = m_pivot + rotation.rotatedVector(m_camera - m_pivot);
        m_yaw += yawDelta;
        m_pitch = pitch;
    } else if (m_gesture == Gesture::Dolly)
        m_camera += forward() * (dx - dy) * distance * .005f * scale;
    else {
        m_yaw += dx * float(sensitivity());
        m_pitch = std::clamp(m_pitch - dy * float(sensitivity()), -89.f, 89.f);
        if (m_gesture == Gesture::Orbit)
            m_camera = m_pivot - forward() * radius;
        else
            m_focusedPlacement.clear();
    }
    changedCamera();
}
QJsonObject Viewport::cameraState() const {
    return {{"position", QJsonArray{m_camera.x(), m_camera.y(), m_camera.z()}},
            {"yaw", double(m_yaw)},
            {"pitch", double(m_pitch)}};
}
void Viewport::applyCamera(const QJsonObject &a) {
    if (a.isEmpty())
        return;
    auto camera = m_camera;
    float yaw = m_yaw, pitch = m_pitch;
    auto number = [](const QJsonValue &v, double lo, double hi) {
        if (!v.isDouble() || !std::isfinite(v.toDouble()) || v.toDouble() < lo || v.toDouble() > hi)
            throw std::runtime_error("Invalid camera value");
        return float(v.toDouble());
    };
    if (a.contains("position")) {
        auto p = a["position"].toArray();
        if (p.size() != 3)
            throw std::runtime_error("Camera position requires [x,y,z]");
        camera = {number(p[0], -1000000, 1000000), number(p[1], -1000000, 1000000),
                  number(p[2], -1000000, 1000000)};
    }
    if (a.contains("yaw"))
        yaw = number(a["yaw"], -360000, 360000);
    if (a.contains("pitch"))
        pitch = number(a["pitch"], -89, 89);
    if (a["reset"].toBool()) {
        resetCamera();
        return;
    }
    stopInput();
    m_focusedPlacement.clear();
    m_camera = camera;
    m_yaw = yaw;
    m_pitch = pitch;
    m_pivot = m_camera + forward() * 75.f;
    changedCamera();
}

void Viewport::jumpTo(int x, int z) {
    if (!m_editor)
        return;
    stopInput();
    m_speed = 35;
    const auto &w = m_editor->world();
    x = std::clamp(x, w.originX, w.originX + w.width - 1);
    z = std::clamp(z, w.originZ, w.originZ + w.depth - 1);
    m_focusedPlacement.clear();
    m_pivot = {x + .5f, float(w.height(x, z) + 1), z + .5f};
    m_camera = m_pivot - QVector3D(-.5f, -.6f, -.65f).normalized() * 75;
    const auto f = (m_pivot - m_camera).normalized();
    m_yaw = qRadiansToDegrees(std::atan2(f.x(), -f.z()));
    m_pitch = qRadiansToDegrees(std::asin(f.y()));
    changedCamera();
}

bool Viewport::dropWater(bool lake,double x,double y,bool excludeSea) {
    if (!m_editor || m_builder || m_editor->inspectionOnly() || m_editor->placementAsset()!="@water" ||
        !std::isfinite(x) || !std::isfinite(y) || x<0 || x>=width() || y<0 || y>=height()) return false;
    const auto farPoint=viewProjection().inverted()*QVector4D(float(x/width()*2-1),float(1-y/height()*2),1,1);
    const auto bed=m_editor->world().raycast(m_camera,farPoint.toVector3DAffine()-m_camera,100000,true);
    return bed.valid && m_editor->placeWater(bed.x,bed.y,bed.z,lake,{},excludeSea);
}
bool Viewport::dropRoad(const QString &from, QPointF point) {
    if (!m_editor || m_builder || m_editor->inspectionOnly() || m_editor->commandBusy() ||
        m_editor->placementAsset()!="@road" || !boundingRect().contains(point) ||
        !std::isfinite(point.x()) || !std::isfinite(point.y()) || width()<1 || height()<1) return false;
    const auto farPoint=viewProjection().inverted()*QVector4D(float(point.x()/width()*2-1),
                                                               float(1-point.y()/height()*2),1,1);
    const auto bed=m_editor->world().raycast(m_camera,farPoint.toVector3DAffine()-m_camera,100000,true);
    return bed.valid && m_editor->placeRoad(bed.x,bed.z,from);
}
QVector3D Viewport::roadAnchor(const wb::RoadNode &n) const {
    return {n.position.x()+.5f, float(wb::roadLevel(m_editor->world(),n)+1), n.position.z()+.5f};
}
bool Viewport::dropAsset(const QString &id, double x, double y) {
    if (!m_editor)
        return false;
    pick({x, y});
    const auto preview = ghostMesh();
    const auto transform = m_ghostTransform;
    // Box-only previews have no mesh upload to wait for.
    // Retire their marker before placement publishes the real node.
    if (m_ghostVolume && !preview) clearAssetPreview();
    const bool ok = m_hit.valid && m_editor->placeAssetInstance(id, m_hit.x, m_hit.y + 1, m_hit.z);
    if (ok) {
        const auto &volumes = m_editor->world().creation.volumes;
        if (std::any_of(volumes.begin(), volumes.end(), [this](const auto &v) {
                return v.id == m_editor->selectedNode();
            })) {
            if (m_editor->tool()!=-1 || !m_editor->placementAsset().isEmpty())
                m_editor->beginPlacement({});
            if (m_gizmoMode!=0) setGizmoMode(0);
        }
        // Publishing a new catalog can clear the drag during placement.
        if (preview) {
            m_ghostVisible = true;
            m_ghostMesh = preview;
            m_ghostTransform = transform;
        }
        m_ghostUntilRevision = m_editor->revision();
        update();
    } else
        clearAssetPreview();
    return ok;
}
void Viewport::clearAssetPreview() {
    m_ghostVisible = false;
    m_ghostVolume = false;
    m_ghostPolygon.clear();
    m_ghostUntilRevision = 0;
    update();
    emit cameraChanged();
}
void Viewport::previewAsset(const QString &id, double x, double y) {
    if (!m_editor || m_editor->commandBusy())
        return;
    m_ghostUntilRevision = 0;
    if (x < 0 || y < 0 || x >= width() || y >= height()) {
        clearAssetPreview();
        return;
    }
    pick({x, y});
    if (!m_hit.valid) {
        clearAssetPreview();
        return;
    }
    auto &state = m_editor->world().creation;
    const QVector3D at(m_hit.x, m_hit.y + 1, m_hit.z);
    auto showBox = [&](const QString &glyph, const QVector3D &low, const QVector3D &high, const QString &name,
                       QVector3D angles = {}, const wb::PcgVolume *shape = nullptr) {
        m_ghostVisible = false;
        m_ghostVolume = true;
        m_ghostName = name;
        m_ghostGlyph = glyph;
        m_ghostMin = low + at;
        m_ghostMax = high + at;
        wb::PcgVolume volume;
        volume.min = m_ghostMin;
        volume.max = m_ghostMax;
        volume.rotation = angles;
        m_ghostBoundsPose = volume.orientation();
        m_ghostPolygon.clear();
        if (shape && !shape->polygon.empty()) {
            m_ghostPolygon = shape->polygonPoints();
            for (auto &p : m_ghostPolygon)
                p += QPointF(at.x(), at.z());
        }
        update();
        emit cameraChanged();
    };
    for (const auto &a : state.pcgAssets)
        if (a.id == id) {
            const auto *g = wb::libraryGraph(state, id);
            return showBox(g && g->surfaceMaterial ? "materialRange" : "range",
                           a.volume.min, a.volume.max, "PCG 范围预览", a.volume.rotation, &a.volume);
        }
    for (const auto &g : state.graphs)
        if (g.id == id)
            return showBox(g.surfaceMaterial ? "material" : "graph", {-32, -32, -32}, {32, 32, 32}, "PCG 范围预览");
    for (const auto &t : m_editor->world().heights.instances)
        if (t.id == id)
            return showBox("terrain", {-t.width * .5f, 0, -t.depth * .5f},
                           {t.width * .5f, float(t.high - t.low), t.depth * .5f}, "地貌覆盖范围");
    // Local structures can be identified without materializing the entire
    // asset-browser model on every pointer sample.
    const auto a = std::find_if(state.assets.begin(), state.assets.end(), [&](const auto &asset) { return asset.id == id; });
    if (a == state.assets.end()) {
        for (const auto &value : m_editor->libraryAssets()) {
            const auto row = value.toMap();
            if (row["id"] != id) continue;
            const float w = row["width"].toFloat(), h = row["height"].toFloat(), d = row["depth"].toFloat();
            if (row["kind"]=="riverProfile")
                return showBox(row["kind"].toString(), {-w*.5f,-h,-w*.5f},{w*.5f,0,w*.5f},row["name"].toString());
            return showBox(row["kind"].toString(), {-w * .5f, 0, -d * .5f}, {w * .5f, h, d * .5f}, row["name"].toString());
        }
        clearAssetPreview();
        return;
    }
    m_ghostVolume = false;
    if ((m_ghostId != id || m_ghostSourceRevision != m_editor->revision()) && !m_ghostWatcher.isRunning()) {
        m_ghostId = id;
        m_ghostSourceRevision = m_editor->revision();
        m_ghostMesh.reset();
        m_ghostWatcher.setFuture(prepareAssetGhost(m_editor->world(), *a));
    }
    m_ghostVisible = m_ghostId == id;
    m_ghostBoundsPose.setToIdentity();
    m_ghostTransform.setToIdentity();
    m_ghostTransform.translate(QVector3D(m_hit.x + .5f, m_hit.y + 1.5f, m_hit.z + .5f));
    m_ghostTransform.rotate(-a->defaultRotation.y(), 0, 1, 0);
    m_ghostTransform.scale(a->defaultScale.x() < 0 ? -1 : 1, 1, a->defaultScale.z() < 0 ? -1 : 1);
    m_ghostTransform.translate(-.5, -.5, -.5);
    m_ghostTransform.scale(std::abs(a->defaultScale.x()), a->defaultScale.y(), std::abs(a->defaultScale.z()));
    m_ghostTransform.translate(-a->pivot);
    m_ghostVolume = true;
    m_ghostGlyph = a->isOpen() ? "open" : "closed";
    m_ghostName = m_ghostMesh ? "资产放置预览" : "正在准备资产预览";
    m_ghostMin = {1e9f, 1e9f, 1e9f};
    m_ghostMax = {-1e9f, -1e9f, -1e9f};
    for (int i = 0; i < 8; ++i) {
        const auto p = m_ghostTransform.map(
            QVector3D(i & 1 ? a->width : 0, i & 2 ? a->height : 0, i & 4 ? a->depth : 0));
        for (int axis = 0; axis < 3; ++axis) {
            m_ghostMin[axis] = std::min(m_ghostMin[axis], p[axis]);
            m_ghostMax[axis] = std::max(m_ghostMax[axis], p[axis]);
        }
    }

    update();
    emit cameraChanged();
}
void Viewport::rebuildMarkerGroups() const {
    const auto &world = m_editor->world();
    const auto &creation = m_editor->renderCreation();
    const auto selection = m_editor->selectedNodes();
    QSet<QString> selected(selection.cbegin(), selection.cend());
    const auto primary = m_editor->selectedNode();
    const bool water = m_editor->placementAsset() == "@water";
    if (m_editor->canMoveInstanceGroup()) selected.unite(m_editor->instanceMoveIds());
    const bool road=m_editor->placementAsset()=="@road";
    const int opts = m_instanceIconOptions;
    // 256-block cells let the camera reject whole groups in a single clip
    // test. Group zero is reserved for terrain and selected or sparse items.
    m_markerGroups.clear();
    m_markerGroups.emplace_back();
    QHash<QPair<int,int>, size_t> buckets;
    size_t count = 0;
    auto add = [&](const QString &id, const QString &name, QVector3D center, const char *kind,
                   int category, bool enabled = true, const QString &glyph = {}) {
        if (!(opts & category)) return;
        const bool active = (water && (category & (WaterIcons | LavaIcons | SeaExclusionIcons))) ||
                            (road && category==RoadIcons);
        const int priority = id == primary || id == "placement-preview" ? 0 :
                             selected.contains(id) ? 1 : active ? 2 : 3;
        if ((opts & SelectedIconsOnly) && priority > 1) return;
        size_t group = 0;
        if (count++ >= 24 && priority > 1 && category != TerrainIcons) {
            const QPair<int,int> key{qFloor(center.x()/256), qFloor(center.z()/256)};
            auto it = buckets.constFind(key);
            if (it == buckets.cend()) {
                group = m_markerGroups.size();
                buckets.insert(key, group);
                m_markerGroups.push_back({center, 0, {}});
            } else group = *it;
            auto &bucket = m_markerGroups[group];
            bucket.radius = std::max(bucket.radius, (center-bucket.center).length());
        }
        m_markerGroups[group].items.push_back({id, name, kind, glyph.isEmpty() ? QString::fromLatin1(kind) : glyph,
                                               center, priority, enabled, category == TerrainIcons});
    };
    if (opts & TerrainIcons) for (const auto &i : world.heights.instances) {
        const auto pivot = i.pivot();
        if (!i.libraryOnly && (world.contains(int(pivot.x()), 0, int(pivot.z())) ||
            (m_gizmoDragging && i.id == m_gizmoInitial.id)))
            add(i.id, i.name, gizmoAnchor(i), "terrain", TerrainIcons, i.enabled);
    }
    if (m_ghostVolume && (!m_ghostVisible || !m_ghostMesh))
        add("placement-preview", m_ghostName, (m_ghostMin + m_ghostMax) * .5f, "volume", VolumeIcons, true, m_ghostGlyph);
    // Interaction kinds stay stable. Resolve shelf glyphs once per edit, outside the projection loop.
    if ((opts & VolumeIcons) && !creation.volumes.empty()) {
        QSet<QString> materials, ranges;
        for (const auto &g : creation.graphs) if (g.surfaceMaterial) materials.insert(g.id);
        for (const auto &a : creation.pcgAssets) {
            ranges.insert(a.id);
            if (materials.contains(a.volume.graphId)) materials.insert(a.id);
        }
        for (const auto &v : creation.volumes) if (v.visible) {
            const bool range = ranges.contains(v.sourceId) || ranges.contains(v.graphId);
            const bool material = materials.contains(v.graphId) || materials.contains(v.sourceId);
            add(v.id, v.name, (v.min + v.max) * .5f, "volume", VolumeIcons, true,
                material ? (range ? "materialRange" : "material") : (range ? "range" : "graph"));
        }
    }
    if ((opts & StructureIcons) && !creation.presets.empty()) {
        QSet<QString> open;
        for (const auto &a : creation.assets) if (a.isOpen()) open.insert(a.id);
        for (const auto &p : creation.presets)
            if (p.enabled) add(p.id, p.name, p.position, "asset", StructureIcons, true,
                               open.contains(p.assetId) ? "open" : "closed");
    }
    if (!water && (opts & RoadIcons)) for (const auto &n : creation.roadNodes)
        if (n.enabled) add(n.id,n.name,roadAnchor(n),"road",RoadIcons);
    if (water || m_editor->canMoveInstanceGroup()) for (const auto &n : creation.waterNodes) {
        if (!water && !selected.contains(n.id)) continue;
        const int category = n.excludeSea ? SeaExclusionIcons : n.lava ? LavaIcons : WaterIcons;
        if (n.enabled && (opts & category))
            add(n.id, n.name, {n.position.x()+.5f, float(wb::waterLevel(world,n)+1), n.position.z()+.5f},
                n.excludeSea ? "excludeSea" : n.basin ? "lake" : "water", category, true,
                n.excludeSea || n.basin ? QString{} : QStringLiteral("riverProfile"));
    }
    m_anchorsDirty = false;
}

int Viewport::iconObjectCeiling(const wb::World &world, int page) const {
    auto &cached = m_iconObjectCeilings[page];
    if (cached >= wb::World::MinY) return cached;
    // Visit only chunks along visible rays. A single block, including a painted
    // overhang above the bed, must never be skipped. Bound work on dense pages
    // by falling back to normal traversal instead of scanning a huge structure.
    int top = wb::World::MinY;
    auto include = [&](const auto &pages) {
        const auto *cells = pages.page(page);
        if (!cells || top == wb::World::MaxY) return;
        if (cells->size() > 4096) {
            top = wb::World::MaxY;
            return;
        }
        uint64_t highest = 0;
        for (const auto &cell : *cells) highest = std::max(highest, cell.first);
        top = std::max(top, wb::World::MinY + 1 + int(highest / world.width / world.depth));
    };
    include(world.overrides);
    include(world.layerCells);
    if (world.generated) {
        include(world.generated->cells);
        const int x = page % world.chunksX() * 16, z = page / world.chunksX() * 16;
        const auto &paint = world.generated->paint;
        auto it = paint.find(wb::GeneratedCreation::tileKey(x,z));
        if (it != paint.end() && top < wb::World::MaxY) {
            const auto &tile = *it->second;
            for (int j = z; j < z+16; ++j) for (int i = x; i < x+16; ++i) {
                auto index = tile.heads[wb::GeneratedCreation::tileIndex(i,j)];
                while (index) {
                    const auto &layer = tile.layers[index-1];
                    top = std::max(top, int(layer.top)+1);
                    index = layer.previous;
                }
            }
        }
    }
    cached = int16_t(top);
    return top;
}

void Viewport::cacheIconTerrainCeilings(const wb::World &world) const {
    if (m_ceilingRevision != m_editor->revision() || m_ceilingGeneration.lock() != world.generated) {
        m_ceilingRevision = m_editor->revision();
        m_ceilingGeneration = world.generated;
        m_iconTerrainCeilings.clear();
    }
    if (!m_iconTerrainCeilings.empty()) return;
    const auto scene=m_editor->scene();
    // Exact cutouts retain the full-resolution min/max of each terrain chunk.
    // Reuse them across navigation snapshots. A late or provisional snapshot
    // cannot prove a ray is clear, so edits fall back to exact column queries.
    if (!scene || scene==m_invalidIconScene.lock() || scene->provisional || !m_editor->matchesIconTerrainRevision(scene->sourceRevision) ||
        scene->generated!=world.generated || scene->partitions!=world.heights.partitions ||
        scene->worldArea!=QRect(world.originX,world.originZ,world.width,world.depth) ||
        scene->farTiles.empty() || world.imported || m_editor->terrainSolo() ||
        !world.bedPreview.isEmpty()) return;
    const int stride=world.chunksX();
    m_iconTerrainCeilings.assign(size_t(stride)*world.chunksZ(),wb::World::MaxY);
    for (const auto &tile:scene->farTiles) {
        if (!tile.mesh || tile.mesh->provisional || tile.mesh->terrainRanges.empty()) continue;
        const auto &area=tile.area;
        const int x=area.x()-world.originX, z=area.y()-world.originZ;
        if ((x&15) || (z&15) || !scene->worldArea.contains(area)) continue;
        const int across=(area.width()+15)/16;
        const auto &ranges=tile.mesh->terrainRanges;
        if (ranges.size()!=size_t(across)*((area.height()+15)/16)) continue;
        for (int row=0;row<(area.height()+15)/16;++row)
            for (int col=0;col<across;++col) {
                const auto h=ranges[row*across+col];
                if (h.high>=h.low)
                    m_iconTerrainCeilings[(z/16+row)*stride+x/16+col]=h.high;
            }
    }
}

QVariantMap Viewport::ProjectedMarker::snapshot() const {
    return {{QStringLiteral("id"),anchor->id}, {QStringLiteral("name"),anchor->name},
            {QStringLiteral("x"),pos.x()}, {QStringLiteral("y"),pos.y()}, {QStringLiteral("w"),distance},
            {QStringLiteral("scale"),scale}, {QStringLiteral("selected"),anchor->priority<=1},
            {QStringLiteral("enabled"),anchor->enabled}, {QStringLiteral("kind"),QString::fromLatin1(anchor->kind)},
            {QStringLiteral("glyph"),anchor->glyph}};
}

QVariantList Viewport::creationOverlay() const {
    if (!projectMarkers()) return {};
    if (m_visibleMarkers.isEmpty()) {
        m_visibleMarkers.reserve(m_projectedMarkers.size());
        for (const auto &item : m_projectedMarkers)
            m_visibleMarkers.append(item.snapshot());
    }
    return m_visibleMarkers;
}

bool Viewport::projectMarkers() const {
    // Map tools own their own badges. Do not project invisible PCG,
    // asset and network icons or run their voxel occlusion rays.
    if (!m_editor || m_builder || !m_showInstanceIcons || width() < 1 || height() < 1 ||
        m_editor->tool() >= 7 || (m_editor->tool() >= 0 && m_editor->tool() <= 5)) return {};
    if (!m_iconsDirty) return true;
    QElapsedTimer timer;
    timer.start();
    const auto &world=m_editor->world();
    const bool generationChanged=m_iconGeneration.lock()!=world.generated;
    if (m_anchorsDirty || generationChanged) rebuildMarkerGroups();
    const auto transform = viewProjection();
    const int opts = m_instanceIconOptions;
    const bool compact = opts & CompactIcons;
    // Grid traversal cannot jump over a one-cell ridge. Reuse heights on
    // overlapping rays without allocating a world-sized visibility buffer.
    if (m_iconHeights.empty() || generationChanged || m_iconWorldRevision!=m_editor->revision()) {
        m_iconGeneration=world.generated;
        m_iconObjectCeilings.clear();
        // Small editing projects use a proportionally smaller cache.
        if (m_markerGroups.size()>1 || (!m_markerGroups.empty() && !m_markerGroups.front().items.empty()))
            m_iconHeights.assign(world.width<512 && world.depth<512 ? 16384 : 262144,{});
        else
            m_iconHeights.clear();
        m_iconWorldRevision=m_editor->revision();
    }
    if (!m_iconHeights.empty())
        cacheIconTerrainCeilings(world);
    const bool useCeilings=m_iconTerrainCeilings.size()==size_t(world.chunksX())*world.chunksZ() &&
                           world.bedPreview.isEmpty() && !m_editor->terrainSolo();
    if (useCeilings && m_iconObjectCeilings.empty())
        m_iconObjectCeilings.assign(m_iconTerrainCeilings.size(),wb::World::MinY-1);
    int skipped=0;
    auto hidden = [&](QVector3D anchor, const MarkerAnchor &item) {
        const auto ray=m_camera-anchor;
        const float length=ray.length();
        const float skip=item.terrain?8.f:.55f;
        if(length<skip+.1f) return false;
        const auto direction=ray/length;
        const auto p=anchor+direction*skip;
        const float end=length-skip-.1f;
        // A previously hidden marker often still crosses exactly the same
        // opaque voxel. Only reuse an actual intersection, never a time delay.
        if(item.occluded && item.testedRevision==m_iconWorldRevision) {
            float enter=0,exit=end;
            for(int k=0;k<3 && enter<exit;++k) {
                const float lo=item.blocker[k]-p[k];
                if(std::abs(direction[k])<1e-8f) {
                    if(lo>0 || lo<=-1)exit=-1;
                } else {
                    const float a=lo/direction[k],b=(lo+1)/direction[k];
                    enter=std::max(enter,std::min(a,b));
                    exit=std::min(exit,std::max(a,b));
                }
            }
            if(exit>enter+.001f)return true;
        }
        int c[3],step[3];
        float next[3],delta[3];
        for(int k=0;k<3;++k) {
            c[k]=qFloor(p[k]);
            step[k]=direction[k]>=0?1:-1;
            delta[k]=std::abs(direction[k])<1e-8f?1e30f:std::abs(1.f/direction[k]);
            next[k]=delta[k]>1e29f?1e30f:(c[k]+(step[k]>0?1:0)-p[k])/direction[k];
        }
        float t=0;
        int page=-1;
        int ceiling=wb::World::MaxY, clearAbove=wb::World::MaxY;
        bool sparse=false;
        while(t<end && world.contains(c[0],c[1],c[2])) {
            const int axis=next[0]<next[1]?(next[0]<next[2]?0:2):(next[1]<next[2]?1:2);
            const int current=((c[2]-world.originZ)/16)*world.chunksX()+(c[0]-world.originX)/16;
            if (current!=page) {
                page=current;
                sparse=world.overrides.page(page) || world.layerCells.page(page) ||
                    (world.generated && (world.generated->cells.page(page) ||
                        world.generated->paint.contains(wb::GeneratedCreation::tileKey(
                            c[0]-world.originX,c[2]-world.originZ))));
                ceiling=useCeilings ? m_iconTerrainCeilings[page] : wb::World::MaxY;
                clearAbove=ceiling;
                if (sparse && ceiling<wb::World::MaxY)
                    clearAbove=std::max(ceiling,iconObjectCeiling(world,page));
            }
            // Above this bound only authored or generated cells can occlude.
            // Keep the voxel DDA intact so even a one-block wall is tested.
            const bool above=c[1]>=ceiling;
            if (c[1]>=clearAbove) {
                // An upward ray cannot re-enter this chunk's occupied band.
                // Advance to its next horizontal boundary in one operation.
                // Keep the original addition order at each axis for voxel ties.
                if(step[1]>0 && useCeilings) {
                    const int nx=step[0]>0?16-((c[0]-world.originX)&15):1+((c[0]-world.originX)&15);
                    const int nz=step[2]>0?16-((c[2]-world.originZ)&15):1+((c[2]-world.originZ)&15);
                    const float edge=std::min({next[0]+(nx-1)*delta[0],next[2]+(nz-1)*delta[2],end});
                    // Leave the boundary crossing to the regular DDA, including
                    // all tied axes and any step ending on the camera plane.
                    const float safe=edge-std::max(.001f,edge*.00001f);
                    for(int k=0;k<3;++k) {
                        const int limit=k==0?nx-1:k==2?nz-1:wb::World::MaxY-c[1];
                        for(int j=0;j<limit && next[k]<safe;++j) {
                            t=std::max(t,next[k]);
                            c[k]+=step[k];next[k]+=delta[k];++skipped;
                        }
                    }
                    if(c[1]>=wb::World::MaxY)return false;
                    const int exitAxis=next[0]<next[1]?(next[0]<next[2]?0:2):(next[1]<next[2]?1:2);
                    t=next[exitAxis];
                    c[exitAxis]+=step[exitAxis];next[exitAxis]+=delta[exitAxis];++skipped;
                    continue;
                }
                ++skipped;
                t=next[axis];
                c[axis]+=step[axis];
                next[axis]+=delta[axis];
                continue;
            }
            const int col=(c[2]-world.originZ)*world.width+c[0]-world.originX;
            auto &slot=m_iconHeights[((uint32_t(col)*2654435761u)>>14)&(m_iconHeights.size()-1)];
            if (slot.column!=col || (!above && slot.height==wb::World::MaxY)) {
                if (above)
                    slot={col,wb::World::MaxY,0,wb::World::MaxY,true,false};
                else {
                    const int h=world.height(c[0],c[2]);
                    slot={col,int16_t(h),int16_t(world.columnTop(c[0],c[2],h)),int16_t(wb::World::MaxY),sparse,false};
                }
            }
            if((slot.sparse || c[1]<=slot.top) && next[axis]>t+.0001f) {
                if(slot.lastY!=c[1]) {
                    // A conservative bed is sufficient above the measured
                    // column range. Model cells and paint still take priority.
                    const auto block=world.blockAtHeight(c[0],c[1],c[2],above ? ceiling-1 : slot.height);
                    slot.lastY=int16_t(c[1]);
                    slot.blocked=block!=wb::Air && block!=wb::Water && world.models[block]->full &&
                                 !world.models[block]->translucent;
                }
                if(slot.blocked) {
                    // An asset pivot may sit inside its own model.
                    const auto *id=world.generated && (!std::strcmp(item.kind,"asset") || !std::strcmp(item.kind,"road"))
                        ?world.generated->objectCells.get(world.key(c[0],c[1],c[2])):nullptr;
                    if(!id || *id>=world.generated->objects.size() ||
                       world.generated->objects[*id].ownerId!=item.id) {
                        item.blocker={float(c[0]),float(c[1]),float(c[2])};
                        return true;
                    }
                }
            }
            t=next[axis];
            c[axis]+=step[axis];
            next[axis]+=delta[axis];
        }
        return false;
    };

    const float clipX = (transform.row(3)+transform.row(0)).toVector3D().length();
    const float clipY = (transform.row(3)+transform.row(1)).toVector3D().length();
    struct Candidate {
        const MarkerAnchor *marker;
        QPointF pos;
        float distance, scale;
    };
    std::vector<Candidate> candidates;
    candidates.reserve(m_projectedMarkers.size()+m_denseTargets.size());
    for (const auto &group : m_markerGroups) {
        if (&group != &m_markerGroups.front()) {
            const auto q = transform * QVector4D(group.center, 1);
            const auto r = group.radius;
            if (q.w()+r < .15f ||
                std::abs(q.x()) > q.w()+r*clipX || std::abs(q.y()) > q.w()+r*clipY) continue;
        }
        for (const auto &item : group.items) {
            // Selected anchors are in the unculled bucket. Reproject their preview
            // without reclassifying every road, water node and asset in the scene.
            const bool moving = m_groupMove && item.priority <= 1;
            const auto position = moving ? item.position + m_duplicateDelta : item.position;
            const auto q = transform * QVector4D(position, 1);
            if (!(q.w() > .15f && q.z() > -q.w() && q.z() < q.w())) continue;
            const QPointF c((q.x()/q.w()+1)*width()*.5, (1-q.y()/q.w())*height()*.5);
            if (item.terrain) {
                if (!(c.x() > 16 && c.x() < width()-16 && c.y() > 55 && c.y() < height()-65)) continue;
            } else if (!boundingRect().contains(c)) continue;
            // A composited terrain can bury its own editing pivot. Test
            // visibility from its surface without moving the transform gizmo.
            auto sight=position;
            if(item.terrain && !moving && world.contains(qFloor(sight.x()),0,qFloor(sight.z()))) {
                if (item.testedRevision!=m_iconWorldRevision)
                    item.sightY=std::max(sight.y(),float(world.height(qFloor(sight.x()),qFloor(sight.z()))+7));
                sight.setY(item.sightY);
            }
            const bool networkNode=!std::strcmp(item.kind,"water") || !std::strcmp(item.kind,"road");
            const float distance=(position-m_camera).length();
            const float scale=compact && networkNode && item.priority!=0
                ? std::min(1.f,1.f-(distance-28.f)*(.69f/220.f)) : 1.f;
            if (scale<.01f) continue;
            // While translating the previous depth field can occlude a
            // handle with its own source geometry. Re-test on release.
            if (!moving && (item.testedRevision!=m_iconWorldRevision || item.testedFrom!=m_camera)) {
                item.occluded=(item.priority!=0 || networkNode) && hidden(sight,item);
                item.testedFrom=m_camera;
                item.testedRevision=m_iconWorldRevision;
            }
            if (!moving && item.occluded) continue;
            candidates.push_back({&item,c,distance,scale});
        }
    }
    // Keep the delegate order stable while turning. Only rank the nearest
    // network controls if the batch actually exceeds the interaction budget.
    const int limit = compact ? 96 : 512;
    auto network = [](const MarkerAnchor &m) {
        return !std::strcmp(m.kind,"water") || !std::strcmp(m.kind,"road");
    };
    if (candidates.size()>size_t(limit) &&
        std::count_if(candidates.begin(),candidates.end(),[&](const auto &item){return network(*item.marker);})>limit) {
        std::stable_sort(candidates.begin(), candidates.end(), [](const auto &a,const auto &b) {
            if(a.marker->priority!=b.marker->priority)return a.marker->priority<b.marker->priority;
            // Keep a small lead for existing controls to avoid swapping a
            // badge and a point every frame when two nodes are equidistant.
            return a.distance-(a.marker->detailed?3.f:0.f)<b.distance-(b.marker->detailed?3.f:0.f);
        });
    }
    auto *layer = static_cast<NetworkDots *>(m_dotLayer);
    layer->dots.clear();
    m_denseTargets.clear();
    m_visibleMarkers.clear();
    m_projectedMarkers.clear();
    m_projectedMarkers.reserve(candidates.size());
    m_delegateMarkers.clear();
    auto &badges=static_cast<InstanceBadges *>(m_badgeLayer)->badges;
    badges.clear();
    int detailed = 0;
    for (const auto &item : candidates) {
        const bool networkNode = network(*item.marker);
        const float scale=item.scale;
        if (networkNode && detailed>=limit && item.marker->priority!=0) {
            item.marker->detailed=false;
            layer->dots.push_back({item.pos,12.f*scale,!std::strcmp(item.marker->kind,"road")});
            m_denseTargets.push_back({item.pos,item.marker->id,2.f+12.f*scale});
            continue;
        }
        if (networkNode) { ++detailed; item.marker->detailed=true; }
        m_projectedMarkers.push_back({item.marker,item.pos,item.distance,scale});
        // Keep one authoritative picking list. The selected labels and
        // network interaction affordances stay in the foreground QML layer.
        const int kind = InstanceBadges::kind(item.marker->glyph);
        if (candidates.size()>48 && item.marker->priority>1 && kind>=0 && scale==1.f)
            badges.push_back({item.pos,kind,item.marker->enabled});
        else
            m_delegateMarkers.append(m_projectedMarkers.back().snapshot());
    }
    m_iconsDirty = false;
    m_metrics->iconMicros = int(timer.nsecsElapsed()/1000);
    m_metrics->iconTerrainSkips = skipped;
    return true;
}

QVariantMap Viewport::networkSnapshot() const {
    QVariantList nodes, links, falls;
    const bool ports = m_instanceIconOptions & PortIcons;
    const bool wires = m_instanceIconOptions & NetworkLinks;
    if (!m_editor || m_builder || !m_showInstanceIcons || (!ports && !wires) ||
        (m_editor->tool() != -1 && m_editor->placementAsset().isEmpty())) return {};
    const auto &world = m_editor->world();
    const auto &creation = m_editor->renderCreation();
    const bool water = m_editor->placementAsset() == "@water";
    const bool road=m_editor->placementAsset()=="@road";
    if (water ? creation.waterNodes.empty() : (!road || creation.roadNodes.empty())) return {};
    QHash<QString, QVariantMap> byId;
    const auto markers = creationOverlay();
    for (const auto &marker : markers) {
        const auto row = marker.toMap();
        const auto kind = row.value("kind").toString();
        if (water ? (kind != "water" && kind != "lake") : kind!="road") continue;
        if (ports) nodes.append(marker);
        if (wires) byId.insert(row.value("id").toString(), row);
    }
    // Send one bounded snapshot to QML. Avoid exposing thousands of live
    // list elements to JS on every frame.
    int segments = 640;
    if (water && wires && byId.size() >= 2) {
        const auto projected = m_gizmoDragging ? QVariantMap{} : riverLines();
        for (const auto &edge : creation.waterEdges) {
            if (!segments) break;
            if (!edge.enabled || !byId.contains(edge.from) || !byId.contains(edge.to)) continue;
            auto row = edge.toJson().toVariantMap();
            if (world.generated && world.generated->channels)
                row["cut"] = world.generated->channels->cuts.value(edge.id);
            const auto path = projected.value(edge.id).toList();
            QVariantList points;
            const int step = std::max(1, (int(path.size()) + 95) / 96);
            for (qsizetype i = 0; i < path.size() && points.size()+1 < segments; i += step)
                points.append(path[i]);
            segments -= int(points.size()) + 1;
            links.append(QVariantMap{{"edge", row}, {"a", byId.value(edge.from)},
                                     {"b", byId.value(edge.to)}, {"points", points}});
        }
        if (!m_gizmoDragging) falls = waterfallHandles();
    } else if (wires && byId.size() >= 2) {
        const auto transform = viewProjection();
        const auto distance = [](const QVector3D &a, const QVector3D &b) {
            return double((a-b).length());
        };
        int samples = 131072;
        for (const auto &edge : creation.roadEdges) {
            if (segments <= 0 || samples <= 0) break;
            if (!edge.enabled || !byId.contains(edge.from) || !byId.contains(edge.to)) continue;
            QVariantList points;
            bool splittable = false;
            if (!m_gizmoDragging && world.generated) {
                const auto &lines = world.generated->roadLines;
                const auto it = lines.constFind(edge.id);
                if (it != lines.cend() && it->size() > size_t(samples)) continue;
                if (it == lines.cend() || it->size() < 2) {
                    // An unsolved route must still be selectable for disconnect.
                    --segments;
                    links.append(QVariantMap{{"edge",QVariantMap{{"id",edge.id},{"unresolved",true}}},
                        {"a",byId.value(edge.from)},{"b",byId.value(edge.to)},{"points",points}});
                    continue;
                }
                const auto &line = *it;
                samples -= int(line.size());
                double length = 0;
                for (size_t i = 1; i < line.size(); ++i) length += distance(line[i-1], line[i]);
                if (length <= .001) continue;
                const double spacing = length / std::min(96, segments);
                double d = 0, next = spacing;
                bool visible = true;
                for (size_t i = 1; i + 1 < line.size(); ++i) {
                    d += distance(line[i-1], line[i]);
                    if (d < next || d >= length) continue;
                    next = d + spacing;
                    const auto q = transform * QVector4D(line[i] + QVector3D(.5f,1,.5f), 1);
                    if (!(q.w() > .15f && q.z() > -q.w() && q.z() < q.w())) { visible = false; break; }
                    points.append(QVariantMap{{"x", (q.x()/q.w()+1)*width()*.5},
                        {"y", (1-q.y()/q.w())*height()*.5}, {"w", q.w()}, {"ratio", d/length}});
                    if (points.size()+1 >= segments) break;
                }
                if (!visible) continue;
                splittable = line.size() > 2;
            }
            segments -= int(points.size()) + 1;
            const QVariantMap row{{"id",edge.id},{"splittable",splittable}};
            links.append(QVariantMap{{"edge", row}, {"a", byId.value(edge.from)},
                                     {"b", byId.value(edge.to)}, {"points", points}});
        }
    }
    return {{"nodes", nodes}, {"links", links}, {"falls", falls}};
}
QVariantMap Viewport::riverLines() const {
    QVariantMap result;
    if(!m_editor || m_editor->placementAsset()!="@water" || !m_showInstanceIcons ||
       !(m_instanceIconOptions & NetworkLinks))return result;
    QSet<QString> visibleIds;
    const auto markers = creationOverlay();
    for (const auto &m : markers) visibleIds.insert(m.toMap().value("id").toString());
    const auto &world=m_editor->world();
    if(!world.generated || !world.generated->channels)return result;
    const auto &lines=world.generated->channels->lines;
    const auto transform=viewProjection();
    int budget=2048;
    const auto visible=boundingRect().adjusted(-48,-48,48,48);
    for(const auto &edge:m_editor->renderCreation().waterEdges) {
        if (!edge.enabled || !visibleIds.contains(edge.from) || !visibleIds.contains(edge.to)) continue;
        auto it=lines.constFind(edge.id);
        if(it==lines.cend() || it->size()<2 || budget<int(it->size()))continue;
        auto project=[&](QVector3D v) {
            auto p=transform*QVector4D(v,1);
            return p.w()<=.15f ? QPointF(-100,-100) :
                QPointF((p.x()/p.w()+1)*width()*.5,(1-p.y()/p.w())*height()*.5);
        };
        if(!visible.contains(project(it->front())) || !visible.contains(project(it->back())))continue;
        QVariantList path;
        for(size_t i=1;i+1<it->size();++i) {
            const auto p=transform*QVector4D((*it)[i],1);
            if(p.w()<=.15f) {path.clear();break;}
            path.append(project((*it)[i]));
        }
        budget-=int(path.size());
        if(!path.isEmpty())result.insert(edge.id,path);
    }
    return result;
}
QVariantList Viewport::waterfallHandles() const {
    QVariantList handles;
    if (!m_editor || m_editor->placementAsset()!="@water" || m_editor->selectedNode().isEmpty() ||
        !m_showInstanceIcons || !(m_instanceIconOptions & NetworkLinks)) return handles;
    QSet<QString> visibleIds;
    const auto markers = creationOverlay();
    for (const auto &m : markers) visibleIds.insert(m.toMap().value("id").toString());
    const auto &world=m_editor->world();
    if (!world.generated || !world.generated->channels) return handles;
    const auto &guides=world.generated->channels->guides;
    if (guides.isEmpty()) return handles;
    const auto transform=viewProjection();
    for (const auto &e:m_editor->renderCreation().waterEdges) {
        if (!e.enabled || (e.from!=m_editor->selectedNode() && e.to!=m_editor->selectedNode())) continue;
        if (handles.size() >= 16) break;
        if (!visibleIds.contains(e.from) || !visibleIds.contains(e.to)) continue;
        const auto it=guides.constFind(e.id);
        if (it==guides.cend() || it->lip.size()!=91 || it->percent<5 || it->percent>95) continue;
        bool visible=false;
        const auto center=projectPoint(it->lip[it->percent-5],&visible);
        if (!visible || !boundingRect().adjusted(-12,-12,12,12).contains(center)) continue;
        QVariantList points;
        points.reserve(91);
        for (const auto &point : it->lip) {
            const auto q=transform*QVector4D(point,1);
            if (q.w()<=.15f || q.z()<=-q.w() || q.z()>=q.w()) points.append(QVariant());
            else points.append(QPointF((q.x()/q.w()+1)*width()*.5,(1-q.y()/q.w())*height()*.5));
        }
        handles.append(QVariantMap{{"id",e.id},{"percent",it->percent},{"points",points}});
    }
    return handles;
}
