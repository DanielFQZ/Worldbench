#include "ViewportRenderer.h"
#include <QtGlobal>
#include <QtEndian>
#ifdef Q_OS_WIN
#include "Dx12Interop.h"
#endif
#include "Viewport.h"
#include "MapOverlayMesh.h"
#include "OverlayPolygon.h"
#include "VolumeContact.h"
#include "SurfaceMotion.h"
#include "core/RenderSupport.h"
#include "core/LiquidSurface.h"
#include "core/SkyImage.h"
#include <QColor>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QRegularExpression>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>

namespace {
constexpr int UniformFloats = wb::SceneFloats;
using Uniforms = std::array<float, UniformFloats>;

QShader shader(const char *name) {
    QFile f(name);
    if (!f.open(QIODevice::ReadOnly))
        qFatal("Missing shader %s", name);
    return QShader::fromSerialized(f.readAll());
}
struct Target {
    std::unique_ptr<QRhiTexture> color;
    std::unique_ptr<QRhiRenderBuffer> depth;
    std::unique_ptr<QRhiTextureRenderTarget> target;
    std::unique_ptr<QRhiRenderPassDescriptor> pass;
    void create(QRhi *rhi, QSize size, QRhiTexture::Format format, bool mipmapped = false) {
        target.reset();
        pass.reset();
        depth.reset(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, size));
        auto flags = QRhiTexture::Flags(QRhiTexture::RenderTarget);
        if (mipmapped)
            flags |= QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips;
        color.reset(rhi->newTexture(format, size, 1, flags));
        if (!depth->create() || !color->create())
            qFatal("Unable to allocate preview effect target");
        target.reset(rhi->newTextureRenderTarget({QRhiColorAttachment(color.get()), depth.get()}));
        pass.reset(target->newCompatibleRenderPassDescriptor());
        target->setRenderPassDescriptor(pass.get());
        if (!target->create())
            qFatal("Unable to create preview effect target");
    }
};
// Cache horizontal water footprints once per upload. Authored pools and
// transformed structures need not have a corresponding hydrology record.
struct WaterFootprint {
    float y, x0, x1, z0, z1, area;
};
struct GpuChunk {
    uint64_t retainedFrame = 0, cachedFrame = 0;
    std::vector<WaterFootprint> pools;
    void cachePools(const std::vector<wb::Vertex> &water) {
        for (size_t i=0; i+2<water.size(); i+=3) {
            const auto &a=water[i], &b=water[i+1], &c=water[i+2];
            if (a.ny<.99f || a.y!=b.y || a.y!=c.y) continue;
            const float area=.5f*std::abs((b.x-a.x)*(c.z-a.z)-(b.z-a.z)*(c.x-a.x));
            if (!area) continue;
            auto level=std::find_if(pools.begin(),pools.end(),[&](auto &p){return p.y==a.y;});
            if (level==pools.end()) {
                // Bound memory and draw-thread work for tall cascades.
                if (pools.size()>=16) continue;
                pools.push_back({a.y,a.x,a.x,a.z,a.z,0});
                level=std::prev(pools.end());
            }
            level->area+=area;
            level->x0=std::min({level->x0,a.x,b.x,c.x});
            level->x1=std::max({level->x1,a.x,b.x,c.x});
            level->z0=std::min({level->z0,a.z,b.z,c.z});
            level->z1=std::max({level->z1,a.z,b.z,c.z});
        }
    }
    std::shared_ptr<QRhiBuffer> opaque, transparent, water, indices;
    std::unique_ptr<QRhiTexture> colors;
    std::unique_ptr<QRhiShaderResourceBindings> mainBindings, reflectionBindings;
    std::unique_ptr<QRhiBuffer> objectUniform, objectReflectionUniform;
    std::array<std::unique_ptr<QRhiBuffer>, 2> objectShadowUniform;
    std::unique_ptr<QRhiShaderResourceBindings> objectBindings, objectReflectionBindings, objectWaterBindings;
    std::array<std::unique_ptr<QRhiShaderResourceBindings>, 2> objectShadowBindings;
    size_t colorBytes = 0;
    int opaqueCount = 0, transparentCount = 0, waterCount = 0, indexCount = 0;
};
class Renderer final : public QQuickRhiItemRenderer {
#ifdef Q_OS_WIN
    int m_rendererMode = -1;
    bool m_enablePresentation = false, m_navigatingRays = false;
    wb::Dx12Interop m_interop;
    QSize m_sharedPixels, m_requestedPixels;
    QElapsedTimer m_lastResize;
    void configureRenderer(int mode) {
        if (mode == m_rendererMode) return;
        const bool initial = m_rendererMode < 0;
        m_rendererMode = mode;
        // Developer-only native/offscreen overrides must not prevent a
        // subsequent switch to the Qt renderer in a running application.
        const int diagnostic = initial && !mode ? qEnvironmentVariableIntValue("WB_DX12_INTEROP") : 0;
        m_enablePresentation = mode || (diagnostic && qEnvironmentVariableIntValue("WB_DX12_PRESENT") == 1);
        m_presentPipeline.reset();
        m_presentBindings.reset();
        m_presentSource = nullptr;
        m_sharedPixels = m_requestedPixels = {};
        m_sharedScene.reset();
        m_wasEligible = false;
        m_pendingFrames = 0;
        ++m_sharedToken;
        m_interop.configure(mode || diagnostic == 1 || diagnostic == 2, mode || diagnostic == 2,
                            mode == 2 || (diagnostic && qEnvironmentVariableIntValue("WB_DX12_RAYTRACING") == 1),
                            m_enablePresentation);
        if (m_interop.requested() && m_skyTextureValid && m_interopSky.isNull()) m_skyTextureReady = false;
        if (!m_interop.requested()) m_interopSky = {};
        m_shadowReady = m_reflectionReady = false;
    }
    bool matchSharedSize() {
        if (!m_enablePresentation) return true;
        const auto pixels = renderTarget()->pixelSize();
        if (pixels.isEmpty()) return false;
        if (m_requestedPixels != pixels) {
            m_requestedPixels = pixels;
            m_lastResize.start();
        }
        if (pixels == m_sharedPixels) return true;
        // A navigation scale step keeps the aspect ratio and has just two
        // sizes. Switch those immediately to avoid a visible raster-only flash.
        // Debounce a live window resize, which produces many transient sizes.
        const bool scaleStep = m_sharedPixels.isValid() &&
            std::abs(qint64(pixels.width()) * m_sharedPixels.height() -
                     qint64(m_sharedPixels.width()) * pixels.height()) <=
                std::max(pixels.width(),m_sharedPixels.width()) + std::max(pixels.height(),m_sharedPixels.height()) &&
            std::abs(pixels.width() - m_sharedPixels.width()) > m_sharedPixels.width()/16;
        if (m_sharedPixels.isValid() && !scaleStep && m_lastResize.elapsed() < 140) {
            update();
            return false;
        }
        if (!m_interop.setOutputSize(pixels)) return false;
        m_presentPipeline.reset();
        m_presentBindings.reset();
        m_presentSource = nullptr;
        m_sharedPixels = pixels;
        ++m_sharedToken;
        m_pendingFrames = 0;
        return true;
    }
    QImage m_interopSky;
    Uniforms m_sharedView{};
    bool m_sharedGI = false;
    std::weak_ptr<const wb::MeshScene> m_sharedScene;
    uint64_t m_sharedToken = 0;
    std::array<uint64_t, 3> m_effectVersions{1,1,1};
    int m_pendingFrames = 0;
    bool m_wasEligible = false;
    uint64_t m_boundsRevision = 0, m_sharedBoundsRevision = 0;
    std::unique_ptr<QRhiBuffer> m_presentSize;
    std::unique_ptr<QRhiShaderResourceBindings> m_presentBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_presentPipeline;
    QRhiTexture *m_presentSource = nullptr;
#endif
    int m_textureAnisotropy = 8;
    bool m_blockGrid = false, m_transparentWater = false;
    QRhi *m_rhi = nullptr;
    std::unique_ptr<QRhiRenderPassDescriptor> m_mainPass;
    int m_mainSamples = 0;
    // The linear-depth channel shares the scene color attachment. MSAA is
    // resolved before sampling, never by reading the window's back buffer.
    struct ScenePass {
        QSize size;
        int samples=0;
        std::unique_ptr<QRhiTexture> color, multisampled;
        std::unique_ptr<QRhiRenderBuffer> depth;
        std::unique_ptr<QRhiRenderPassDescriptor> pass;
        std::unique_ptr<QRhiTextureRenderTarget> target;
        std::unique_ptr<QRhiShaderResourceBindings> bindings;
        std::unique_ptr<QRhiGraphicsPipeline> resolve;
    };
    std::unique_ptr<ScenePass> m_post;
    std::unique_ptr<QRhiBuffer> m_postUniform;
    bool m_screenGI=false, m_blurEnabled=false;
    QMatrix4x4 m_reproject;
    float m_shutter=0;
    int m_blurStrength=100;
    QSize m_failedPostSize;
    int m_failedPostSamples=0;
    QRhiRenderTarget *sceneTarget() {
        return m_post ? static_cast<QRhiRenderTarget *>(m_post->target.get()) : renderTarget();
    }
    void resetScenePipelines() {
        m_outlinePipe.reset();
        m_opaque.reset();
        m_boundsPipe.reset();
        m_fillPipe.reset();
        m_alpha.reset();
        m_sky.reset();
        m_water.reset();
    }
    void prepareScenePass() {
        const auto size=renderTarget()->pixelSize();
        const int samples=renderTarget()->sampleCount();
        const bool wanted=((m_screenGI && m_environment.enabled) || m_blurEnabled) && !m_builderActive;
        if (m_post && (!wanted || m_post->size!=size || m_post->samples!=samples)) {
            resetScenePipelines();
            m_post.reset();
        }
        if (!wanted || m_post || (size==m_failedPostSize && samples==m_failedPostSamples)) return;
        // Keep the original direct path available under memory pressure.
        const qint64 bytes=qint64(size.width())*size.height()*(8+(samples>1?8*samples:0)+4*samples);
        if (bytes>512ll*1024*1024 ||
            !rhi()->isTextureFormatSupported(QRhiTexture::RGBA16F,QRhiTexture::RenderTarget)) return;
        m_failedPostSize=size;
        m_failedPostSamples=samples;
        auto next=std::make_unique<ScenePass>();
        next->size=size;
        next->samples=samples;
        next->color.reset(rhi()->newTexture(QRhiTexture::RGBA16F,size,1,QRhiTexture::RenderTarget));
        next->depth.reset(rhi()->newRenderBuffer(QRhiRenderBuffer::DepthStencil,size,samples));
        if (!next->color->create() || !next->depth->create()) return;
        QRhiColorAttachment color(next->color.get());
        if (samples>1) {
            next->multisampled.reset(rhi()->newTexture(QRhiTexture::RGBA16F,size,samples,QRhiTexture::RenderTarget));
            if (!next->multisampled->create()) return;
            color.setTexture(next->multisampled.get());
            color.setResolveTexture(next->color.get());
        }
        next->target.reset(rhi()->newTextureRenderTarget({color,next->depth.get()}));
        next->pass.reset(next->target->newCompatibleRenderPassDescriptor());
        next->target->setRenderPassDescriptor(next->pass.get());
        if (!next->target->create()) return;
        next->bindings.reset(rhi()->newShaderResourceBindings());
        using Binding=QRhiShaderResourceBinding;
        next->bindings->setBindings({
            Binding::uniformBuffer(0,Binding::FragmentStage,m_postUniform.get()),
            Binding::sampledTexture(1,Binding::FragmentStage,next->color.get(),m_nearest.get()),
            Binding::sampledTexture(2,Binding::FragmentStage,next->color.get(),m_linear.get())
        });
        if (!next->bindings->create()) return;
        next->resolve=pipeline(":/shaders/outline.vert.qsb",":/shaders/navigation.frag.qsb",
                               next->bindings.get(),renderTarget(),false,true);
        resetScenePipelines();
        m_post=std::move(next);
        m_failedPostSize={};
    }
    std::unique_ptr<QRhiBuffer> m_uniform, m_reflectionUniform;
    std::array<std::unique_ptr<QRhiBuffer>, 2> m_shadowUniform;
    std::unique_ptr<QRhiTexture> m_atlas, m_white, m_skyTexture;
    std::unique_ptr<QRhiTexture> m_seaMask, m_tintTexture;
    QImage m_tintImage;
    QRect m_tintBounds;
    bool m_tintDirty=false;
    std::shared_ptr<const wb::SeaExclusion> m_uploadedSeaMask;
    std::unique_ptr<QRhiSampler> m_atlasSampler, m_nearest, m_surfaceSampler, m_linear, m_skySampler;
    std::unique_ptr<QRhiShaderResourceBindings> m_mainBindings, m_reflectionBindings, m_skyBindings,
        m_reflectionSkyBindings, m_waterBindings, m_boundsBindings;
    std::array<std::unique_ptr<QRhiShaderResourceBindings>, 2> m_shadowBindings, m_shadowSurfaceBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_opaque, m_alpha, m_water, m_sky, m_reflectOpaque, m_reflectAlpha, m_reflectSky,
        m_shadow, m_boundsPipe, m_fillPipe;
    int m_lineCount = 0;
    std::unique_ptr<QRhiBuffer> m_boundsBuffer;
    std::vector<wb::Vertex> m_boundsVertices;
    bool m_boundsDirty = true;
    // Unselected PCG prisms are world-space geometry. Their vertices do not
    // change with the camera, projection, hovered block or visibility of badges.
    struct StaticPrism {
        QVector3D lo, hi, rotation;
        std::vector<QPointF> ring;
        bool matches(const wb::PcgVolume &v) const {
            return lo==v.min && hi==v.max && rotation==v.rotation &&
                ring.size()==v.polygon.size() &&
                std::equal(ring.begin(),ring.end(),v.polygon.begin(),[](QPointF a,QPointF b){
                    return a.x()==b.x() && a.y()==b.y();
                });
        }
    };
    std::vector<StaticPrism> m_staticPrisms;
    std::shared_ptr<const wb::MapOverlayMesh> m_savedOverlay, m_draftOverlay;
    std::array<Target, 2> m_shadows;
    Target m_reflection, m_selectionMask;
    std::unique_ptr<QRhiBuffer> m_maskUniform, m_occlusionUniform;
    std::unique_ptr<QRhiShaderResourceBindings> m_maskBindings, m_outlineBindings, m_occlusionBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_maskPipe, m_outlinePipe, m_occlusionPipe;
    wb::MeshPtr m_builderSelection;
    QMatrix4x4 m_builderSelectionMatrix;
    bool m_builderActive = false;
    QString m_selectedId;
    QStringList m_selectionOrder;
    QSet<QString> m_selectedIds;
    struct MaskDraw {
        std::unique_ptr<QRhiBuffer> uniform;
        std::unique_ptr<QRhiShaderResourceBindings> bindings;
    };
    std::vector<MaskDraw> m_extraMasks;
    struct PreviewDraw : MaskDraw {
        std::unique_ptr<QRhiShaderResourceBindings> water;
    };
    std::vector<PreviewDraw> m_copyDraws;
    bool m_additive = false;
    wb::MeshPtr m_proxy, m_seaPreview;
    std::shared_ptr<const wb::WorldPartitions> m_previewPartitions;
    QRect m_previewArea;
    float m_desiredSea = 0, m_mirrorPlane = 0;
    int m_planeMisses = 0;
    float m_nextPlane = 0;
    // Sample the current view, not the whole channel map. One planar capture
    // is shared by the dominant visible level. Other levels use sky reflection.
    float visiblePlane() {
        const auto sea=seaSurface();
        if (m_seaPreview || !m_scene) return sea;
        const auto area=m_scene->worldArea;
        std::map<float,int> scores;
        struct Sample { QVector3D ray; int weight; float hit=-1000.f, coverage=1.f; };
        std::array<Sample,81> samples;
        int count=0;
        for (int j=-4;j<=4;++j) for (int i=-4;i<=4;++i) {
            const auto ray=m_skyRays.map(QVector3D(.18f*i,.18f*j,0));
            if (ray.y()<-.0001f) samples[count++]={ray,11-std::abs(i)-std::abs(j)};
        }
        auto consider=[&](const wb::MeshPtr &mesh,const QMatrix4x4 *model=nullptr) {
            if (!mesh || mesh->water.empty()) return;
            const auto it=m_chunks.find(mesh);
            if (it==m_chunks.end() || it->second.pools.empty()) return;
            if (!model && it->second.pools.size()==1 && it->second.pools.front().y==sea) return;
            if (!wb::visibleMesh(*mesh,model ? m_matrix * *model : m_matrix)) return;
            // Intersect in local space so a rotated pool keeps its footprint.
            if (model && model->mapVector({0,1,0}).normalized().y()<.9999f) return;
            const auto inverse=model ? model->inverted() : QMatrix4x4();
            for (const auto &level:it->second.pools) {
                const float y=model ? model->map(QVector3D(0,level.y,0)).y() : level.y;
                if (y==sea || y>=m_camera.y()-.05f) continue;
                const float coverage=std::min(1.f,level.area/((level.x1-level.x0)*(level.z1-level.z0)));
                for (int i=0;i<count;++i) {
                    auto &s=samples[i];
                    if (y<=s.hit) continue;
                    const auto p=inverse.map(m_camera+s.ray*((y-m_camera.y())/s.ray.y()));
                    if (p.x()>=level.x0 && p.x()<level.x1 && p.z()>=level.z0 && p.z()<level.z1) {
                        s.hit=y;
                        s.coverage=coverage;
                    }
                }
            }
        };
        for (const auto &mesh:m_scene->chunks) consider(mesh);
        for (const auto &tile:m_scene->farTiles) consider(tile.mesh);
        for (const auto &[mesh,model]:m_objectTransforms) consider(mesh,&model);
        for (int k=0;k<count;++k) {
            const auto &[ray,baseWeight,pool,coverage]=samples[k];
            const int weight=std::max(1,qRound(coverage*baseWeight));
            if (!m_scene->generated || !m_scene->generated->channels ||
                m_scene->generated->channels->levels.empty()) {
                if (pool>-1000.f) scores[pool]+=weight;
                continue;
            }
            const auto &channels=*m_scene->generated->channels;
            auto sample=[&](float plane) {
                const auto p=m_camera+ray*((plane-m_camera.y())/ray.y());
                if(!(p.x()>=area.left() && p.x()<area.right()+1 && p.z()>=area.top() && p.z()<area.bottom()+1))return -1000.f;
                const int x=int(std::floor(p.x())),z=int(std::floor(p.z()));
                if (m_scene->partitions && !m_scene->partitions->visible(x,z)) return -1000.f;
                const int col=(z-area.y())*area.width()+x-area.x();
                auto top=channels.top.find(col);
                if (top==channels.top.end()) return -1000.f;
                const float surface=wb::liquidSurface(top->second);
                const auto &exclusions=m_scene->generated->excludedSea;
                if (surface < sea && (!exclusions || !exclusions->contains(x,z))) return -1000.f;
                return surface;
            };
            // Candidate heights come from major water levels and the previous
            // capture. Validate the ray against the actual wet column.
            float hit=pool;
            auto test=[&](float plane) {
                if (plane>=m_camera.y() || plane<=hit) return;
                const float y=sample(plane);
                if (y<m_camera.y() && y>hit && sample(y)==y) hit=y;
            };
            test(m_mirrorPlane);
            for (int plane:channels.levels) test(wb::liquidSurface(plane-1));
            if (hit>-1000.f) scores[hit]+=hit==pool ? weight : baseWeight;
        }
        // A single stray river sample should not take the mirror from the sea.
        int best=11;
        float result=sea;
        for (const auto &[plane,score]:scores)
            if (score>best) {result=float(plane);best=score;}
        // Prevent a handful of samples on the next terrace from replacing
        // the active plane for just one frame. Never retain a submerged view.
        if (m_reflectionReady && m_reflectedScene && m_reflectedScene->generated==m_scene->generated &&
            m_mirrorPlane<m_camera.y()-.05f &&
            result!=m_mirrorPlane) {
            const auto previous=scores.find(m_mirrorPlane);
            if(previous!=scores.end() && previous->second*5>=best*4) result=m_mirrorPlane;
            if(result!=m_mirrorPlane) {
                if(m_nextPlane!=result){m_nextPlane=result;m_planeMisses=0;}
                if(++m_planeMisses<3){update();return m_mirrorPlane;}
            }
        }
        m_planeMisses=0;
        return result;
    }
    bool m_seaEditing = false;
    float seaSurface() const { return m_seaPreview ? m_desiredSea : m_scene ? m_scene->seaSurface : 0; }
    std::map<wb::MeshPtr, GpuChunk, std::owner_less<wb::MeshPtr>> m_chunks;
    std::shared_ptr<const wb::AssetLibrary> m_uploadedAssets;
    bool m_textureReady = false, m_whiteReady = false, m_skyTextureReady = false, m_skyTextureValid = false;
    QString m_skyTexturePath, m_uploadedSkyTexturePath;
    wb::Environment m_environment, m_reflectedEnvironment;
    std::shared_ptr<RenderMetrics> m_metrics;
    std::shared_ptr<const wb::MeshScene> m_scene, m_shadowScene, m_reflectedScene;
    std::shared_ptr<const wb::MeshScene> m_requestedScene, m_stagingScene;
    std::shared_ptr<const char> m_residentObjects;
    std::set<wb::MeshPtr, std::owner_less<wb::MeshPtr>> m_sceneMeshes;
    std::vector<wb::MeshPtr> m_stageMeshes;
#ifdef Q_OS_WIN
    std::vector<wb::MeshPtr> m_upcoming;
#endif
    size_t m_stageCursor = 0;
    uint64_t m_residencyFrame = 0;
    // When two complete snapshots (including unused LODs) cannot coexist,
    // stage only the meshes needed by the current draw and effects passes.
    bool m_streamVisible = false, m_allocationFailed = false;
    uint64_t m_meshBudget = 0, m_residentBytes = 0;
    std::weak_ptr<const wb::ChunkMesh> m_failedUpload;
    uint64_t m_failedBytes = 0;
    std::set<wb::MeshPtr, std::owner_less<wb::MeshPtr>> m_stagePins;
    std::set<wb::MeshPtr, std::owner_less<wb::MeshPtr>> m_missing;
    static constexpr size_t UploadBatch = 8ull * 1024 * 1024;
    unsigned m_uploadRetry = 0;
    std::shared_ptr<std::atomic_int> m_frames;
    QMatrix4x4 m_matrix, m_skyRays, m_reflectedView, m_reflectionSample;
    std::array<QMatrix4x4, 2> m_shadowView, m_shadowSample;
    QVector3D m_camera, m_shadowSun;
    QRectF m_shadowFootprint;
    float m_groundClearance = 100000.f;
    wb::Hit m_hit;
    QRect m_selection;
    int m_radius = 4, m_tool = 0, m_brushShape = 0;
    QMatrix4x4 m_brushInverse;
    double m_decay = 0;
    QElapsedTimer m_clock;
    bool m_shadowReady = false, m_reflectionReady = false;
    bool m_navigating = false, m_hadLivePlacement = false, m_deferredFarShadow = false;
    std::array<bool, 2> m_qtShadowStale{};
    bool m_qtMirrorStale = false;
    bool m_reusedAerialMirror = false;
    QVector3D m_mirrorEye, m_mirrorDirection;
    float m_capturedPlane = 0;
    // Slot zero is a zero offset for ordinary geometry. Scatter draws select
    // contiguous runs of offsets in the same frame buffer, one run per LOD/pass.
    struct InstanceRange { quint32 offset = 0, count = 1; };
    std::unique_ptr<QRhiBuffer> m_instances;
    size_t m_uploadBytes = 0;
    std::vector<uint16_t> m_shortIndices;
    int m_draws = 0, m_shadowQuality = 2;
    std::array<int, 2> m_shadowSizes{4096, 2048};
    // The render thread only needs placements and one optional carve pivot.
    // Structure parts and nested block arrays must stay out of the frame copy.
    std::vector<wb::AssetPreset> m_presets;
    QHash<QString, size_t> m_presetIndex;
    std::optional<QMatrix4x4> m_proxyTransform;
    wb::VolumeContact m_contact;
    std::vector<QPointF> m_capPoints;
    std::vector<std::array<int, 3>> m_capTriangles;
    QVector3D m_duplicateOffset;
    wb::SceneMotion m_motion;
    uint64_t m_previewSource = 0;
    bool m_editingSurface = false, m_comparePoses = false;
    wb::MeshPtr m_buildingMesh;
    QMatrix4x4 m_buildingMatrix;
    std::vector<wb::MeshPtr> m_buildingTiles;
    uint64_t m_buildingCommit = 0;
    wb::MeshPtr m_ghost;
    uint64_t m_ghostCommit = 0;
    QMatrix4x4 m_ghostMatrix;
    std::map<wb::MeshPtr, QMatrix4x4, std::owner_less<wb::MeshPtr>> m_objectTransforms,
        m_lastObjectTransforms;
    QMatrix4x4 objectTransform(const wb::MeshScene::Object &object) const {
        QMatrix4x4 pose;
        if (object.ownerId != object.placement.id) {
            pose.translate(m_motion.offset(object));
            return pose;
        }
        const auto it = m_presetIndex.constFind(object.ownerId);
        if (it == m_presetIndex.cend()) return {};
        const auto &p = m_presets[*it];
        const auto shift = m_motion.shift(object.ownerId);
        if (p.scale == object.placement.scale && p.rotation == object.placement.rotation) {
            pose.translate(p.position - object.placement.position + shift);
            return pose;
        }
        pose.translate(shift);
        return pose * placementMatrix(p) * placementMatrix(object.placement).inverted();
    }
    void bindWater() {
        m_copyDraws.clear();
        m_waterBindings = waterBindings(m_uniform.get());
        for (auto &[mesh, chunk] : m_chunks)
            chunk.objectWaterBindings.reset();
    }
    std::unique_ptr<QRhiShaderResourceBindings> waterBindings(QRhiBuffer *uniform) {
        auto result = std::unique_ptr<QRhiShaderResourceBindings>(rhi()->newShaderResourceBindings());
        result->setBindings(
            {QRhiShaderResourceBinding::uniformBuffer(
                 0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
                 uniform),
             QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage,
                                                       m_shadows[0].color.get(), m_nearest.get()),
             QRhiShaderResourceBinding::sampledTexture(3, QRhiShaderResourceBinding::FragmentStage,
                                                       m_shadows[1].color.get(), m_nearest.get()),
             QRhiShaderResourceBinding::sampledTexture(4, QRhiShaderResourceBinding::FragmentStage,
                                                       m_reflection.color.get(), m_surfaceSampler.get()),
             QRhiShaderResourceBinding::sampledTexture(6, QRhiShaderResourceBinding::FragmentStage,
                                                       m_seaMask ? m_seaMask.get() : m_white.get(), m_nearest.get()),
             QRhiShaderResourceBinding::sampledTexture(7, QRhiShaderResourceBinding::FragmentStage,
                                                       m_tintTexture.get(), m_nearest.get())});
        if (!result->create())
            qFatal("Unable to bind water effects");
        return result;
    }

    std::unique_ptr<QRhiShaderResourceBindings> bindings(QRhiBuffer *uniform, QRhiTexture *atlas,
                                                         QRhiSampler *sampler, bool shadows = true,
                                                         bool required = true) {
        auto b = std::unique_ptr<QRhiShaderResourceBindings>(rhi()->newShaderResourceBindings());
        std::vector<QRhiShaderResourceBinding> list{QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, uniform)};
        if (atlas)
            list.push_back(QRhiShaderResourceBinding::sampledTexture(
                1, QRhiShaderResourceBinding::FragmentStage, atlas, sampler));
        if (shadows)
            for (int i = 0; i < 2; ++i)
                list.push_back(
                    QRhiShaderResourceBinding::sampledTexture(2 + i, QRhiShaderResourceBinding::FragmentStage,
                                                              m_shadows[i].color.get(), m_nearest.get()));
        if (shadows)
            list.push_back(QRhiShaderResourceBinding::sampledTexture(6, QRhiShaderResourceBinding::FragmentStage,
                m_seaMask ? m_seaMask.get() : m_white.get(), m_nearest.get()));
        if (shadows)
            list.push_back(QRhiShaderResourceBinding::sampledTexture(7, QRhiShaderResourceBinding::FragmentStage,
                m_tintTexture.get(), m_nearest.get()));
        b->setBindings(list.begin(), list.end());
        if (!b->create()) {
            if (required)
                qFatal("Unable to create preview shader bindings");
            return {};
        }
        return b;
    }
    std::unique_ptr<QRhiShaderResourceBindings> skyBindings(QRhiBuffer *uniform) {
        auto b = std::unique_ptr<QRhiShaderResourceBindings>(rhi()->newShaderResourceBindings());
        b->setBindings({QRhiShaderResourceBinding::uniformBuffer(0,
                                                                 QRhiShaderResourceBinding::VertexStage |
                                                                     QRhiShaderResourceBinding::FragmentStage,
                                                                 uniform),
                        QRhiShaderResourceBinding::sampledTexture(5, QRhiShaderResourceBinding::FragmentStage,
                                                                  m_skyTexture.get(), m_skySampler.get())});
        if (!b->create())
            qFatal("Unable to create sky shader bindings");
        return b;
    }
    void atlasBindings() {
        m_shadow.reset();
        m_opaque.reset();
        m_alpha.reset();
        m_boundsPipe.reset(); m_fillPipe.reset();
        m_water.reset();
        m_reflectOpaque.reset();
        m_reflectAlpha.reset();
        m_reflectSky.reset();
        m_maskPipe.reset();
        m_occlusionPipe.reset();
        m_outlinePipe.reset();
        m_extraMasks.clear();
        m_copyDraws.clear();
        m_maskBindings = bindings(m_maskUniform.get(), m_atlas.get(), m_atlasSampler.get(), false);
        m_occlusionBindings = bindings(m_occlusionUniform.get(), m_atlas.get(), m_atlasSampler.get(), false);
        m_mainBindings = bindings(m_uniform.get(), m_atlas.get(), m_atlasSampler.get());
        m_reflectionBindings = bindings(m_reflectionUniform.get(), m_atlas.get(), m_atlasSampler.get());
        for (int i = 0; i < 2; ++i)
            m_shadowBindings[i] =
                bindings(m_shadowUniform[i].get(), m_atlas.get(), m_atlasSampler.get(), false);
    }
    void uploadSeaMask(QRhiResourceUpdateBatch *updates) {
        const auto mask=m_scene && m_scene->generated ? m_scene->generated->excludedSea : nullptr;
        if (mask==m_uploadedSeaMask) return;
        const QSize size=mask ? QSize(mask->stride,mask->depth) : QSize();
        if (!m_seaMask || !mask || m_seaMask->pixelSize()!=size) {
            // Keep all resident geometry when a project first enables a mask.
            // Only the texture bindings need replacement. The 1x1 white texture
            // is never sampled when there is no mask.
            std::unique_ptr<QRhiTexture> replacement;
            if (mask) {
                replacement.reset(rhi()->newTexture(QRhiTexture::R8,size));
                if (!replacement->create()) {
                    m_uploadedSeaMask.reset();
                    return;
                }
            }
            replacement.swap(m_seaMask);
            m_mainBindings=bindings(m_uniform.get(),m_atlas.get(),m_atlasSampler.get());
            m_reflectionBindings=bindings(m_reflectionUniform.get(),m_atlas.get(),m_atlasSampler.get());
            bindWater();
            for (auto &[mesh,c]:m_chunks) {
                if (c.colors) {
                    c.mainBindings=bindings(m_uniform.get(),c.colors.get(),m_surfaceSampler.get());
                    c.reflectionBindings=bindings(m_reflectionUniform.get(),c.colors.get(),m_surfaceSampler.get());
                }
                if (c.objectUniform) {
                    c.objectBindings=bindings(c.objectUniform.get(),m_atlas.get(),m_atlasSampler.get());
                    c.objectReflectionBindings=bindings(c.objectReflectionUniform.get(),m_atlas.get(),m_atlasSampler.get());
                }
            }
        }
        if (mask) {
            updates->uploadTexture(m_seaMask.get(),QRhiTextureUploadDescription({QRhiTextureUploadEntry(
                0,0,QRhiTextureSubresourceUploadDescription(mask->bits))}));
            m_uploadBytes+=mask->bits.size();
        }
        m_uploadedSeaMask=mask;
    }
    void rebuildPipelines() {
        if (!m_rhi || !m_mainBindings || !m_skyBindings || !m_waterBindings || !m_reflection.target)
            return;
        if (!m_shadow)
            m_shadow = pipeline(":/shaders/shadow.vert.qsb", ":/shaders/shadow.frag.qsb",
                                m_shadowBindings[0].get(), m_shadows[0].target.get());
        if (!m_reflectOpaque)
            m_reflectOpaque = pipeline(":/shaders/voxel.vert.qsb", ":/shaders/voxel.frag.qsb",
                                       m_reflectionBindings.get(), m_reflection.target.get());
        if (!m_reflectAlpha)
            m_reflectAlpha = pipeline(":/shaders/voxel.vert.qsb", ":/shaders/transparent.frag.qsb",
                                      m_reflectionBindings.get(), m_reflection.target.get(), true);
        if (!m_reflectSky)
            m_reflectSky = pipeline(":/shaders/sky.vert.qsb", ":/shaders/sky.frag.qsb",
                                    m_reflectionSkyBindings.get(), m_reflection.target.get(), false, true);
        if (!m_opaque)
            m_opaque = pipeline(":/shaders/voxel.vert.qsb", ":/shaders/voxel.frag.qsb", m_mainBindings.get(),
                                sceneTarget());
        if (!m_fillPipe)
            m_fillPipe = pipeline(":/shaders/bounds.vert.qsb", ":/shaders/bounds.frag.qsb",
                                  m_boundsBindings.get(), sceneTarget(), true);
        if (!m_boundsPipe)
            m_boundsPipe = pipeline(":/shaders/bounds.vert.qsb", ":/shaders/bounds.frag.qsb",
                                    m_boundsBindings.get(), sceneTarget(), true, false, true);
        if (!m_alpha)
            m_alpha = pipeline(":/shaders/voxel.vert.qsb", ":/shaders/transparent.frag.qsb", m_mainBindings.get(),
                               sceneTarget(), true);
        if (!m_sky)
            m_sky = pipeline(":/shaders/sky.vert.qsb", ":/shaders/sky.frag.qsb", m_skyBindings.get(),
                             sceneTarget(), false, true);
        if (!m_water)
            m_water = pipeline(":/shaders/voxel.vert.qsb", ":/shaders/water.frag.qsb", m_waterBindings.get(),
                               sceneTarget(), true);
    }
    std::unique_ptr<QRhiGraphicsPipeline> pipeline(const char *vert, const char *frag,
                                                   QRhiShaderResourceBindings *srb, QRhiRenderTarget *rt,
                                                   bool alpha = false, bool sky = false, bool lines = false, bool optional = false) {
        auto p = std::unique_ptr<QRhiGraphicsPipeline>(rhi()->newGraphicsPipeline());
        p->setShaderStages(
            {{QRhiShaderStage::Vertex, shader(vert)}, {QRhiShaderStage::Fragment, shader(frag)}});
        if (!sky) {
            QRhiVertexInputLayout layout;
            layout.setBindings({QRhiVertexInputBinding(sizeof(wb::Vertex)),
                                QRhiVertexInputBinding(12, QRhiVertexInputBinding::PerInstance)});
            layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                                  {0, 1, QRhiVertexInputAttribute::Float3, 12},
                                  {0, 2, QRhiVertexInputAttribute::Float4, 24},
                                  {0, 3, QRhiVertexInputAttribute::Float2, 40},
                                  {1, 4, QRhiVertexInputAttribute::Float3, 0}});
            p->setVertexInputLayout(layout);
        }
        p->setTopology(lines ? QRhiGraphicsPipeline::Lines : QRhiGraphicsPipeline::Triangles);
        p->setCullMode(QRhiGraphicsPipeline::None);
        p->setDepthTest(!sky);
        p->setDepthWrite(!alpha && !sky);
        p->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
        QRhiGraphicsPipeline::TargetBlend blend;
        // The final texture is composed into a native window. Coverage and material
        // opacity affect RGB inside the pass; the resolved window must stay opaque.
        if (rt == renderTarget() || (m_post && rt==sceneTarget() && alpha))
            blend.colorWrite = QRhiGraphicsPipeline::R | QRhiGraphicsPipeline::G | QRhiGraphicsPipeline::B;
        if (alpha) {
            blend.enable = true;
            blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
            blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        }
        p->setTargetBlends({blend});
        p->setSampleCount(rt->sampleCount());
        p->setShaderResourceBindings(srb);
        p->setRenderPassDescriptor(rt == renderTarget() ? m_mainPass.get() : rt->renderPassDescriptor());
        if (!p->create()) {
            if (optional) return {};
            qFatal("Unable to create terrain/effect graphics pipeline");
        }
        return p;
    }
    void initialize(QRhiCommandBuffer *) override {
        // QQuickRhiItem keeps this renderer with its QRhi. A new scene graph gets
        // a new renderer; render-target resizing only rebuilds compatible pipes.
        if (!m_rhi) {
            m_rhi = rhi();
            m_clock.start();
            auto uniform = [&](int size) {
                auto b = std::unique_ptr<QRhiBuffer>(
                    rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, size));
                if (!b->create())
                    qFatal("Unable to allocate uniform buffer");
                return b;
            };
            m_postUniform = uniform(96);
            m_maskUniform = uniform(64);
            m_occlusionUniform = uniform(64);
            m_uniform = uniform(UniformFloats * 4);
            m_reflectionUniform = uniform(UniformFloats * 4);
            for (int i = 0; i < 2; ++i) {
                m_shadowUniform[i] = uniform(64);
                m_shadows[i].create(rhi(), QSize(m_shadowSizes[i], m_shadowSizes[i]), QRhiTexture::R32F);
            }
            m_atlas.reset(rhi()->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
            m_white.reset(rhi()->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
            m_skyTexture.reset(rhi()->newTexture(QRhiTexture::RGBA32F, QSize(2048, 1024)));
            // Stable SRB across edits. Only the populated rows are uploaded.
            m_tintTexture.reset(rhi()->newTexture(QRhiTexture::RGBA8, QSize(1024,1024)));
            if (!m_atlas->create() || !m_white->create() || !m_skyTexture->create() || !m_tintTexture->create())
                qFatal("Unable to create fallback texture");
            auto sampler = [&](QRhiSampler::Filter filter, QRhiSampler::Filter mip) {
                auto s = std::unique_ptr<QRhiSampler>(rhi()->newSampler(
                    filter, filter, mip, QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
                if (!s->create())
                    qFatal("Unable to create sampler");
                return s;
            };
            // The shader preserves magnified pixel art using texelFetch, then blends
            // to trilinear filtering before the texture reaches pixel frequency.
            m_atlasSampler.reset(rhi()->newSampler(QRhiSampler::Linear, QRhiSampler::Linear,
                                                   QRhiSampler::Linear, QRhiSampler::ClampToEdge,
                                                   QRhiSampler::ClampToEdge));
            if (!m_atlasSampler->create())
                qFatal("Unable to create atlas sampler");
            m_nearest = sampler(QRhiSampler::Nearest, QRhiSampler::None);
            m_linear = sampler(QRhiSampler::Linear, QRhiSampler::None);
            m_surfaceSampler = sampler(QRhiSampler::Linear, QRhiSampler::Linear);
            m_skySampler.reset(rhi()->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
                                                 QRhiSampler::Repeat, QRhiSampler::ClampToEdge));
            if (!m_skySampler->create())
                qFatal("Unable to create sky sampler");
            atlasBindings();
            m_skyBindings = skyBindings(m_uniform.get());
            m_reflectionSkyBindings = skyBindings(m_reflectionUniform.get());
            // D3D11 caches native shader register mappings on the SRB's first
            // use. Bounds has no fragment textures: sharing the voxel SRB here
            // initializes it with a different mapping when an overview renders
            // before any exact chunks (e.g. reopening a project with PCG boxes).
            // Later terrain then samples a shadow map as its atlas and turns red.
            m_boundsBindings = bindings(m_uniform.get(), nullptr, nullptr, false);
            for (int i = 0; i < 2; ++i)
                m_shadowSurfaceBindings[i] =
                    bindings(m_shadowUniform[i].get(), m_white.get(), m_nearest.get(), false);
        }
        // Expanding the asset drawer changes the viewport dimensions. Keep a
        // compatible pass of our own so graphics pipelines can survive the Qt
        // target's lifetime. A format or MSAA change still rebuilds them.
        const auto *pass = renderTarget()->renderPassDescriptor();
        if (!m_mainPass || m_mainSamples != renderTarget()->sampleCount() || !m_mainPass->isCompatible(pass)) {
            resetScenePipelines();
            m_post.reset();
#ifdef Q_OS_WIN
            m_presentPipeline.reset();
#endif
            m_mainPass.reset(pass->newCompatibleRenderPassDescriptor());
            m_mainSamples = renderTarget()->sampleCount();
        }
        const QSize viewSize = renderTarget()->pixelSize();
        const float scale = std::min(.5f, 1024.f / std::max(viewSize.width(), viewSize.height()));
        const QSize reflectSize(std::max(64, int(viewSize.width() * scale)),
                                std::max(64, int(viewSize.height() * scale)));
        if (!m_reflection.target || m_reflection.color->pixelSize() != reflectSize) {
            m_reflectOpaque.reset();
            m_reflectAlpha.reset();
            m_reflectSky.reset();
            m_water.reset();
            m_waterBindings.reset();
            m_reflection.create(rhi(), reflectSize, QRhiTexture::RGBA8, true);
            m_reflectionReady = false;
            bindWater();
        }
        rebuildPipelines();
    }
    void updateBounds(const Viewport &viewport) {
        std::vector<wb::Vertex> vertices = viewport.builderGroundVertices();
        auto box = [&](QVector3D lo, QVector3D hi, bool selected, float opacity, const QMatrix4x4 &pose) {
            auto vertex = [&](int i) {
                auto p = pose.map(
                    QVector3D(i & 1 ? hi.x() : lo.x(), i & 2 ? hi.y() : lo.y(), i & 4 ? hi.z() : lo.z()));
                vertices.push_back({p.x(), p.y(), p.z(), 0, 1, 0, selected ? 1.f : .41f,
                                    selected ? .64f : .55f, selected ? .15f : .60f, opacity, -1, -1});
            };
            for (int i = 0; i < 8; ++i)
                for (int bit : {1, 2, 4})
                    if (!(i & bit)) {
                        vertex(i);
                        vertex(i | bit);
                    }
        };
        std::vector<wb::Vertex> fills;
        // Bounds are recorded during synchronize(), while the GUI thread is
        // blocked. Bound reuse to static volumes with identical contours.
        const auto &creation = viewport.editor()->renderCreation();
        // A saved or draft marker shares the buffer. Even an unchanged
        // prism set must not suppress a tint update or a removed overlay.
        const auto saved=viewport.mapOverlayMesh(false), draft=viewport.mapOverlayMesh(true);
        const bool canReuse = vertices.empty() && !saved && !draft && !m_savedOverlay && !m_draftOverlay &&
            viewport.showInstanceBounds() && !m_builderActive && !m_comparePoses &&
            !viewport.hasGhostBounds() && m_motion.group.isNull() && m_duplicateOffset.isNull() &&
            viewport.editor()->tool()!=8 && creation.volumes.size()>=32 &&
            std::none_of(creation.volumes.begin(),creation.volumes.end(),[&](const auto &v){
                return m_selectedIds.contains(v.id) || &viewport.volumeForDisplay(v)!=&v;
            });
        if (canReuse) {
            size_t index=0;
            for (const auto &v:creation.volumes) {
                if (!v.visible || v.scope!="polygon") continue;
                if (index==m_staticPrisms.size() || !m_staticPrisms[index].matches(v)) {
                    index=0;
                    break;
                }
                ++index;
            }
            if (index && index==m_staticPrisms.size()) return;
        }
        m_staticPrisms.clear();
        auto prism = [&](const std::vector<QPointF> &ring, float low, float high, const QMatrix4x4 &pose,
                         bool selected, bool cap, bool surface) {
            if (ring.size() < 3) return;
            const auto ink = !selected ? QVector3D(.57f,.75f,.81f) :
                             surface ? QVector3D(1.f,.78f,.42f) : QVector3D(.44f,.89f,.74f);
            auto point = [&](size_t i, float y) {
                return pose.map(QVector3D(float(ring[i].x()),y,float(ring[i].y())));
            };
            auto line = [&](QVector3D p, QVector3D q) {
                const auto d=q-p;
                if (d.isNull()) return;
                // Equal screen-space width for the implicit rectangle and
                // every edited contour, including slanted edges and pillars.
                const float radius=selected?.9f:.5f;
                const auto stroke=[&](float offset) {
                    for (const auto &v : {p,q})
                        vertices.push_back({v.x(),v.y(),v.z(),d.x(),d.y(),d.z(),
                                            ink.x(),ink.y(),ink.z(),1,-2.f,offset});
                };
                stroke(-radius);
                stroke(radius);
                if (selected) stroke(0);
            };
            for (size_t i=0,j=ring.size()-1;i<ring.size();j=i++) {
                line(point(j,low),point(i,low));
                line(point(j,high),point(i,high));
                line(point(i,low),point(i,high));
            }
            if (!cap) return;
            if (ring != m_capPoints) {
                m_capPoints = ring;
                m_capTriangles = wb::triangulateOverlay(ring);
            }
            for (const auto &tri : m_capTriangles)
                for (int index : tri) {
                    const auto p=point(index,high);
                    fills.push_back({p.x(),p.y(),p.z(),0,1,0,ink.x(),ink.y(),ink.z(),.095f,-1,-1});
                }
        };
        // Visibility is independent of icon picking, tool previews and map overlays.
        if (viewport.showInstanceBounds()) for (const auto &stored : creation.volumes) {
            if (!stored.visible || stored.scope!="polygon") continue;
            const auto &v = viewport.volumeForDisplay(stored);
            if (canReuse) m_staticPrisms.push_back({v.min,v.max,v.rotation,v.polygon});
            const auto pose = v.orientation();
            const bool selected = m_selectedIds.contains(v.id);
            const bool active = selected && m_selectedIds.size()==1 && !m_builderActive &&
                                viewport.editor()->tool()==-1;
            const auto *graph = selected ? wb::libraryGraph(creation,v.graphId) : nullptr;
            const bool material = graph && graph->surfaceMaterial;
            const bool duplicate = selected && !m_duplicateOffset.isNull() && !m_builderActive;
            // Transition controls generation strength, not a second selectable volume.
            const auto ring=v.polygonPoints();
            QMatrix4x4 move;
            move.translate(m_motion.shift(v.id));
            prism(ring, v.min.y(), v.max.y(), move*pose, selected, active, material);
            if (active)
                m_contact.append(vertices,v,material ? QVector3D(1.f,.78f,.42f) : QVector3D(.44f,.89f,.74f),
                                 viewport.editor()->world(),m_requestedScene,viewport.editor()->revision());
            if (duplicate) {
                QMatrix4x4 shift;
                shift.translate(m_duplicateOffset);
                prism(ring, v.min.y(), v.max.y(), shift*pose, true, false, material);
            }
        }
        if (viewport.showInstanceBounds() && (!m_duplicateOffset.isNull() || !m_motion.group.isNull()) && !m_builderActive) {
            QMatrix4x4 shift;
            shift.translate(m_duplicateOffset + m_motion.group);
            for (const auto &t : viewport.editor()->world().heights.instances)
                if (!t.libraryOnly && m_selectedIds.contains(t.id))
                    box({0, float(t.low), 0}, {float(t.width), float(t.high), float(t.depth)},
                        true, 1.f, shift * t.localToWorld());
        }
        if (viewport.hasGhostBounds()) {
            if (viewport.ghostPolygon().empty())
                box(viewport.ghostMin(), viewport.ghostMax(), true, .85f, viewport.ghostBoundsPose());
            else
                prism(viewport.ghostPolygon(), viewport.ghostMin().y(), viewport.ghostMax().y(),
                      viewport.ghostBoundsPose(), true, false, false);
        }
        if (m_builderActive) viewport.builderOverlayGeometry(&vertices,&fills);
        else if (m_comparePoses && !m_inspection) {
            const auto *editor=viewport.editor();
            wb::SurfaceMotion surface(fills,vertices);
            m_previewSource=surface.brush(editor->pickWorld(),editor->recentStamps(),m_scene->sourceRevision);
            if (surface.append(editor->pickWorld(),creation,*m_scene,m_motion))
                m_previewSource=editor->revision();
        }
        if (saved || draft) {
            // Retain the combined GPU buffer while navigating. Compare just
            // the independent native line prefix and fill suffix, never copy
            // or scan the entire cached marker geometry on a camera update.
            const auto lines=vertices.size()+(saved?saved->lines.size():0)+(draft?draft->lines.size():0);
            const auto total=lines+fills.size()+(saved?saved->fills.size():0)+(draft?draft->fills.size():0);
            if (saved==m_savedOverlay && draft==m_draftOverlay && lines==size_t(m_lineCount) &&
                total==m_boundsVertices.size() &&
                (vertices.empty() || std::memcmp(vertices.data(),m_boundsVertices.data(),vertices.size()*sizeof(wb::Vertex))==0) &&
                (fills.empty() || std::memcmp(fills.data(),m_boundsVertices.data()+total-fills.size(),fills.size()*sizeof(wb::Vertex))==0))
                return;
            vertices.reserve(total);
            for (const auto &mesh:{saved,draft})
                if (mesh) vertices.insert(vertices.end(),mesh->lines.begin(),mesh->lines.end());
        }
        // Moving a point on an open sketch, renaming it or changing a label
        // does not invalidate a potentially large, unchanged coverage table.
        const auto sameTint=[](const auto &a,const auto &b) {
            if (a==b) return true;
            if (!a || !b) return (a?a:b)->tint.texels.empty();
            return a->tint.step==b->tint.step && a->tint.texels==b->tint.texels;
        };
        const auto &world=viewport.editor()->world();
        const QRect tintBounds(world.originX,world.originZ,world.width,world.depth);
        if (!sameTint(saved,m_savedOverlay) || !sameTint(draft,m_draftOverlay) ||
            (!m_tintImage.isNull() && m_tintBounds!=tintBounds)) {
            const auto count=(saved?saved->tint.texels.size():0)+(draft?draft->tint.texels.size():0);
            m_tintImage={};
            m_tintDirty=false;
            if (count && count<=1024*1024) {
                m_tintBounds=tintBounds;
                m_tintImage=QImage(1024,int((count+1023)/1024),QImage::Format_RGBA8888);
                if (!m_tintImage.isNull()) {
                    auto *out=m_tintImage.bits();
                    for (const auto &mesh:{saved,draft}) {
                        if (!mesh || mesh->tint.texels.empty()) continue;
                        const auto &table=mesh->tint.texels;
                        qToLittleEndian<quint32>(table.data(),qsizetype(table.size()),out);
                        out+=4*table.size();
                    }
                    std::memset(out,0,m_tintImage.sizeInBytes()-4*count);
                    m_tintDirty=true;
                }
            }
#ifdef Q_OS_WIN
            ++m_boundsRevision;
#endif
        }
        m_savedOverlay=saved;
        m_draftOverlay=draft;
        const bool splitChanged=m_lineCount!=int(vertices.size());
        m_lineCount=int(vertices.size());
        for (const auto &mesh:{saved,draft})
            if (mesh) vertices.insert(vertices.end(),mesh->fills.begin(),mesh->fills.end());
        vertices.insert(vertices.end(),fills.begin(),fills.end());
        if (splitChanged || vertices.size() != m_boundsVertices.size() ||
            (!vertices.empty() && std::memcmp(vertices.data(), m_boundsVertices.data(),
                                              vertices.size() * sizeof(wb::Vertex)) != 0)) {
#ifdef Q_OS_WIN
            ++m_boundsRevision;
#endif
            m_boundsVertices = std::move(vertices);
            m_boundsDirty = true;
        }
    }
    bool m_inspection = false;
    void synchronize(QQuickRhiItem *item) override {
        auto *v = static_cast<Viewport *>(item);
        m_navigating = v->navigatingEffects();
#ifdef Q_OS_WIN
        configureRenderer(v->rendererMode());
        m_navigatingRays = v->navigatingRays();
#endif
        if (m_builderActive != bool(v->builder()))
            m_outlinePipe.reset();
        m_builderActive = bool(v->builder());
        m_builderSelection = v->builderSelectionMesh();
        m_builderSelectionMatrix = v->builderSelectionMatrix();
        m_buildingMesh = v->buildingMesh();
        m_additive = v->additivePreview();
        m_buildingMatrix = v->buildingMatrix();
        m_buildingTiles = v->buildingTiles();
        m_buildingCommit = v->buildingCommit();
        m_screenGI=v->screenGI();
        m_blurEnabled=v->motionBlur();
        m_shutter=v->shutterFraction();
        m_blurStrength=v->motionBlurStrength();
        m_matrix = v->viewProjection();
        m_skyRays = v->skyRays();
        if (m_shutter>0) {
            // Reconstruct a world direction with camera-space Z = -1. Input
            // clip.w is one, skyRays() uses near=1 and far=2. Translation is
            // kept separately to avoid cancellation at large world positions.
            const auto &inv=m_skyRays;
            auto basis=QMatrix4x4();
            basis.setColumn(0,QVector4D(inv.column(0).toVector3D(),0));
            basis.setColumn(1,QVector4D(inv.column(1).toVector3D(),0));
            basis.setColumn(2,QVector4D(inv.column(3).toVector3D(),0));
            basis.setColumn(3,QVector4D(v->cameraDelta(),1));
            m_reproject=v->previousProjection()*basis;
        }
        m_shadowQuality = v->shadowQuality();
        m_ghost = v->ghostMesh();
        m_ghostCommit = v->ghostCommit();
        m_ghostMatrix = v->ghostTransform();
        m_camera = v->camera();
        m_hit = v->hit();
        m_frames = v->frameCounter();
        m_metrics = v->renderMetrics();
        if (v->editor()) {
            m_inspection = v->editor()->inspectionOnly();
            m_previewSource = 0;
            m_editingSurface = v->editor()->interactiveSurface();
#ifdef Q_OS_WIN
            m_navigatingRays |= m_editingSurface && v->rendererMode()==2;
#endif
            m_requestedScene = v->editor()->scene();
            const auto &ground=v->editor()->world();
            const int eyeX=qFloor(m_camera.x()),eyeZ=qFloor(m_camera.z());
            m_groundClearance=!m_inspection && !m_builderActive && std::max(ground.width,ground.depth)>=2048 &&
                m_camera.y()<wb::World::MaxY+128 && ground.visiblePartition(eyeX,eyeZ)
                ? m_camera.y()-std::max(float(ground.height(eyeX,eyeZ)+1),float(ground.seaLevel))
                : 100000.f;
            // Resource-pack replacement still owns its atlas transition. Terrain
            // changes with the same atlas stage separately from the displayed scene.
            if (!m_scene || m_scene->assets != m_requestedScene->assets) {
                m_scene = m_requestedScene;
                m_stagingScene.reset();
                m_stagePins.clear();
                m_streamVisible = false;
                m_failedUpload.reset();
                m_stageMeshes.clear();
            }
            m_selectedId = v->editor()->selectedNode();
            const auto selected = v->editor()->selectedNodes();
            if (selected != m_selectionOrder) {
                m_selectionOrder = selected;
                m_selectedIds = QSet<QString>(selected.cbegin(), selected.cend());
            }
            const auto &creation = v->editor()->renderCreation();
            // Do not depend on the world revision here: drag previews can
            // change the pose without publishing a new revision.
            if (m_presets != creation.presets) {
                const bool changedIds = m_presets.size() != creation.presets.size() ||
                    !std::equal(m_presets.begin(), m_presets.end(), creation.presets.begin(),
                                [](const auto &a, const auto &b) { return a.id == b.id; });
                m_presets = creation.presets;
                if (changedIds) {
                    m_presetIndex.clear();
                    m_presetIndex.reserve(qsizetype(m_presets.size()));
                    for (size_t i = 0; i < m_presets.size(); ++i)
                        m_presetIndex.insert(m_presets[i].id, i);
                }
            }
            m_duplicateOffset = v->duplicateOffset();
            // No per-node hash allocation or preview sampling during ordinary flight.
            m_comparePoses = !m_builderActive && m_scene && m_scene->epoch==m_requestedScene->epoch &&
                (m_editingSurface || v->editor()->assetBusy() || m_scene->provisional || !v->editor()->matchesIconTerrainRevision(m_scene->sourceRevision) ||
                 m_scene->generated!=ground.generated || &creation!=&ground.creation || m_stagingScene);
            m_motion.synchronize(creation, v->editor()->instanceMoveIds(),v->groupMoveOffset(),m_comparePoses);
            m_proxy = v->selectionProxy();
            m_proxyTransform.reset();
            const auto proxy = m_presetIndex.constFind(m_selectedId);
            if (m_proxy && proxy != m_presetIndex.cend()) {
                const auto &p = m_presets[*proxy];
                if (p.enabled) for (const auto &a : creation.assets)
                    if (a.id == p.assetId && a.placement == "carve") {
                        QMatrix4x4 move;
                        move.translate(m_motion.shift(p.id));
                        m_proxyTransform = move * placementMatrix(p);
                        m_proxyTransform->translate(-a.pivot);
                        break;
                    }
            }
            updateBounds(*v);
            m_environment = v->editor()->world().environment.lighting();
            m_desiredSea = wb::liquidSurface(v->editor()->seaLevel());
            m_seaEditing = v->editor()->seaLevelEditing();
            m_blockGrid = v->blockGrid();
            m_transparentWater = v->transparentWater() && !m_builderActive;
            m_textureAnisotropy = v->textureAnisotropy();
            m_radius = v->editor()->radius();
            m_brushInverse.setToIdentity();
            const auto &field = v->editor()->world().heights;
            for (const auto &terrain : field.instances)
                if (!terrain.libraryOnly && terrain.id == field.activeTarget) {
                    auto transform = terrain.localToWorld();
                    if (terrain.edits)
                        transform.scale(
                            std::max(1, terrain.width - 1) / float(std::max(1, terrain.edits->width - 1)), 1,
                            std::max(1, terrain.depth - 1) / float(std::max(1, terrain.edits->depth - 1)));
                    m_brushInverse = transform.inverted();
                    break;
                }
            m_tool = v->editor()->tool();
            m_brushShape = v->editor()->brushShape();
            m_decay = v->editor()->brushDecay();
            m_selection = v->editor()->selectionRect();
            m_skyTexturePath = v->editor()->world().environment.skyTexturePath;
        }
    }
    QMatrix4x4 textureMatrix(const QMatrix4x4 &view) const {
        QMatrix4x4 bias;
        bias.translate(.5f, .5f, rhi()->isClipDepthZeroToOne() ? 0.f : .5f);
        bias.scale(.5f, rhi()->isYUpInFramebuffer() ? .5f : -.5f, rhi()->isClipDepthZeroToOne() ? 1.f : .5f);
        return bias * rhi()->clipSpaceCorrMatrix() * view;
    }
    struct ShadowView {
        QMatrix4x4 view;
        float bias;
    };
    ShadowView lightView(const QRectF &receiver, int resolution) const {
        const auto sun = m_environment.sunDirection();
        QMatrix4x4 light;
        light.lookAt(sun * 1000.f, {}, std::abs(sun.y()) > .98 ? QVector3D(0, 0, 1) : QVector3D(0, 1, 0));
        QVector3D lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
        auto include = [&](QRectF box, bool xy) {
            for (float x : {float(box.left()), float(box.right())})
                for (float z : {float(box.top()), float(box.bottom())})
                    for (float y : {float(wb::World::MinY), float(wb::World::MaxY)}) {
                        const auto p = light.map(QVector3D(x, y, z));
                        for (int a = xy ? 0 : 2; a < 3; ++a) {
                            lo[a] = std::min(lo[a], p[a]);
                            hi[a] = std::max(hi[a], p[a]);
                        }
                    }
        };
        include(receiver, true);
        // Depth uses ALL casters, not just the camera frustum: a mountain behind
        // the viewer must still cast onto a visible lake or ground patch.
        include(QRectF(m_scene->worldArea), false);
        const float half = std::max(hi.x() - lo.x(), hi.y() - lo.y()) * .5f + 2.f;
        const float texel = 2.f * half / resolution;
        float cx = std::floor((lo.x() + hi.x()) * .5f / texel) * texel;
        float cy = std::floor((lo.y() + hi.y()) * .5f / texel) * texel;
        QMatrix4x4 projection;
        projection.ortho(cx - half, cx + half, cy - half, cy + half, -hi.z() - 4.f, -lo.z() + 4.f);
        return {projection * light, std::max(.12f, texel * .65f) / (hi.z() - lo.z() + 8.f)};
    }
    // Rank once per frame for both eyes and every object. A continuous
    // cutoff prevents the tail of the list popping during camera motion.
    struct LocalLights {
        struct Candidate { float score; QVector3D p, flux; };
        std::array<Candidate,wb::HazeLights+1> lights{};
        int count = 0;
        void add(const wb::ChunkMesh &mesh, const QVector3D &eye, const QMatrix4x4 &pose) {
            for (const auto &light : mesh.emitters) {
                const auto p = pose.map(light.center);
                const float d2 = (p-eye).lengthSquared();
                if (d2 >= 96*96) continue;
                const float power = std::max({light.flux.x(), light.flux.y(), light.flux.z()});
                const float fade = std::clamp((96*96-d2)/4096.f,0.f,1.f);
                const float score = power * fade / (25.f + d2);
                int i = count;
                if (count == int(lights.size()) && lights[--i].score >= score) continue;
                while (i && lights[i-1].score < score) {
                    lights[i] = lights[i-1];
                    --i;
                }
                lights[i] = {score,p,light.flux*fade};
                count = std::min(count+1,int(lights.size()));
            }
        }
        // Conservative sphere/plane tests for 16 columns and 12 rows.
        // Two masks select any tile; no texture allocation or readback.
        std::array<uint32_t,28> masks{};
        void project(const QMatrix4x4 &view, float haze) {
            const float radius = 2.4f + 2.6f*haze;
            for (int axis=0; axis<2; ++axis) {
                const int cells = axis ? 12 : 16;
                auto plane = [&](int edge) {
                    auto p = view.row(axis) - view.row(3)*(2.f*edge/cells-1.f);
                    return p / std::max(1.e-6f,p.toVector3D().length());
                };
                auto low = plane(0);
                for (int j=0; j<cells; ++j) {
                    auto high = plane(j+1);
                    auto &mask = masks[axis*16+j];
                    for (int i=0; i<std::min(wb::HazeLights,count); ++i) {
                        const auto p = QVector4D(lights[i].p,1);
                        if (QVector4D::dotProduct(low,p) >= -radius &&
                            QVector4D::dotProduct(high,p) <= radius)
                            mask |= 1u<<i;
                    }
                    low = high;
                }
            }
        }
        void pack(Uniforms &u) const {
            if (!count) return;
            u[201] = 1.f;
            std::copy(masks.begin(),masks.end(),u.begin()+204+4*wb::HazeLights);
            const float cutoff = lights.back().score;
            u[200] = float(std::min(wb::HazeLights,count));
            for (int i=0; i<int(u[200]); ++i) {
                const auto &[score,p,flux] = lights[i];
                const float fade = cutoff > 0 ? std::min(1.f, 5.f*(score/cutoff-1.f)) : 1.f;
                int rgb = 0;
                for (int c=0; c<3; ++c) {
                    u[204+i*4+c] = p[c];
                    rgb |= std::clamp(qRound(flux[c]*fade*127.f),0,255) << (8*c);
                }
                u[207+i*4] = float(rgb);
            }
        }
    } m_lights;
    Uniforms sceneUniform(const QMatrix4x4 &view, QVector3D camera, bool reflection, bool shadows,
                          const std::array<ShadowView, 2> &shadowViews) {
        Uniforms u{};
        const auto mvp = rhi()->clipSpaceCorrMatrix() * view;
        std::memcpy(u.data(), mvp.constData(), 64);
        u[16] = camera.x();
        u[17] = camera.y();
        u[18] = camera.z();
        u[20] = m_hit.x + .5f;
        u[21] = m_hit.y + .5f;
        u[22] = m_hit.z + .5f;
        u[23] = float(m_radius);
        std::memcpy(u.data() + 184, m_brushInverse.constData(), 64);
        u[24] = !reflection && m_hit.valid && m_tool >= 0 && m_tool <= 5;
        u[25] = m_tool == 5 ? 1.f : float(m_tool);
        u[26] = float(m_brushShape);
        u[27] = (m_tool == 0 || m_tool == 1 || m_tool == 5) ? float(1 - m_decay) : 1.f;
        if (!reflection && m_tool==8 && !m_tintImage.isNull()) {
            u[20]=float(m_tintBounds.x());
            u[21]=float(m_tintBounds.y());
            u[22]=float(m_tintBounds.width());
            u[23]=float(m_tintBounds.height());
            u[24]=-1;
            u[25]=m_savedOverlay?float(m_savedOverlay->tint.step):0.f;
            u[26]=m_draftOverlay?float(m_draftOverlay->tint.step):0.f;
            u[27]=m_savedOverlay?float(m_savedOverlay->tint.texels.size()):0.f;
        }
        u[28] = float(m_selection.left());
        u[29] = float(m_selection.top());
        u[30] = float(m_selection.right() + 1);
        u[31] = float(m_selection.bottom() + 1);
        u[32] = !reflection && m_selection.isValid();
        const auto sun = m_environment.sunDirection();
        u[36] = sun.x();
        u[37] = sun.y();
        u[38] = sun.z();
        u[39] = m_environment.sun ? m_environment.sunIntensity / 100.f : 0;
        auto color = [&](int offset, const QString &name, float w) {
            QColor c(name);
            u[offset] = c.redF();
            u[offset + 1] = c.greenF();
            u[offset + 2] = c.blueF();
            u[offset + 3] = w;
        };
        color(40, m_environment.skyColor, m_environment.sky ? m_environment.skyIntensity / 100.f : 0);
        color(44, m_environment.groundColor, std::exp2(m_environment.exposure / 10.f));
        color(48, m_environment.sunColor, m_environment.enabled ? 1.f : 0.f);
        color(52, m_environment.horizonColor, m_environment.atmosphere ? m_environment.haze / 100.f : 0);
        u[56] = m_environment.sky;
        // sky.frag uses bit 0 for the disc and bit 1 for night.
        u[57] = (m_environment.sun ? 1.f : 0.f) + (m_environment.night ? 2.f : 0.f);
        u[58] = m_environment.atmosphere;
        u[59] = rhi()->clipSpaceCorrMatrix()(1, 1);
        auto sky = m_skyRays;
        if (reflection) sky.setRow(1, -sky.row(1));
        std::memcpy(u.data() + 60, sky.constData(), 64);
        for (int i = 0; i < 2; ++i)
            std::memcpy(u.data() + 76 + i * 16, m_shadowSample[i].constData(), 64);
        std::memcpy(u.data() + 108, m_reflectionSample.constData(), 64);
        u[124] = float(std::fmod(m_clock.elapsed() * .001 * m_environment.waveSpeed / 35.f, 3600.));
        u[125] = m_environment.waterWaves ? m_environment.waveStrength / 100.f : 0;
        u[126] = m_environment.waterReflections && m_reflectionReady;
        u[127] = reflection ? m_mirrorPlane : seaSurface();
        u[147] = m_mirrorPlane;
        u[128] = shadows;
        u[129] = 1.f / m_shadowSizes[0];
        u[130] = reflection;
        u[131] = m_environment.waveDensity / 100.f;
        u[132] = shadowViews[0].bias;
        u[133] = shadowViews[1].bias;
        u[134] = m_environment.cloudDensity / 100.f;
        // Independent of water speed, the wave clock wrap and camera movement.
        u[135] = float(m_clock.elapsed() * .001 * m_environment.cloudSpeed / 100.);
        u[136] = m_environment.waterDepthFade / 100.f;
        u[137] = m_environment.waterFoamStrength / 100.f;
        // Water vertex alpha stores depth over a 64-block range. Keep the
        // foam control in the same unit so a UI value of N means roughly N
        // blocks of shoreline instead of turning the entire shallow shelf
        // into foam when N is above one.
        u[138] = m_environment.waterFoamWidth / 64.f;
        u[139] = m_environment.clouds && m_environment.sky;
        u[140] = m_skyTextureValid && !m_skyTexturePath.isEmpty() && m_environment.sky;
        u[141] = float(m_textureAnisotropy);
        u[144] = m_environment.waterFogDensity / 100.f;
        u[145] = float(m_environment.waterFogStart);
        // The reflected eye is virtual. No segment of the reflected sky
        // or onshore geometry travels through water.
        u[146] = !reflection && m_environment.water && !m_transparentWater;
        u[142] = m_transparentWater;
        color(148, m_environment.waterFogColor, 1);
        color(152, m_environment.waterSurfaceColor, 1);
        color(156, m_environment.waterReflectionColor, 1);
        color(160, m_environment.waterFoamColor, 1);
        if (m_uploadedSeaMask) {
            u[19]=1;
            u[151]=float(m_uploadedSeaMask->originX);
            u[155]=float(m_uploadedSeaMask->originZ);
            u[159]=m_uploadedSeaMask->contains(int(std::floor(camera.x())),int(std::floor(camera.z())));
            u[163]=bool(m_seaPreview);
        }
        u[166] = float(m_atlas->pixelSize().width());
        // Sign encodes the grid toggle, magnitude supplies the physical
        // raster height for emitter coverage during navigation scaling.
        u[167] = (m_blockGrid ? 1.f : -1.f) * renderTarget()->pixelSize().height();
        u[164] = 1.f / m_shadowSizes[1];
        m_lights.pack(u);
        QMatrix4x4 identity;
        std::memcpy(u.data() + 168, identity.constData(), 64);
        return u;
    }
    static uint64_t meshGpuBytes(const wb::ChunkMesh &mesh) {
        return (mesh.opaque.size() + mesh.transparent.size() + mesh.water.size()) * sizeof(wb::Vertex) +
               mesh.gpuIndexBytes() + mesh.surfaceColorBytes();
    }
    // Repainted pages can share immutable vertex and index buffers with the
    // displayed scene while their new color texture is staged independently.
    // The map's value addresses stay stable until their individual eviction.
    // Multiple recolors can own one buffer. Keep it chargeable and reusable
    // even when the most recently uploaded recolor is superseded.
    std::map<const char *, std::vector<const GpuChunk *>> m_surfaceSources;
    const GpuChunk *residentGeometry(const wb::MeshPtr &src) const {
        if (!src->surfaceGeometry) return nullptr;
        const auto it = m_surfaceSources.find(src->surfaceGeometry.get());
        return it == m_surfaceSources.end() ? nullptr : it->second.back();
    }
    void clearResidents() {
        m_surfaceSources.clear();
        m_chunks.clear();
        m_residentBytes = 0;
        m_failedUpload.reset();
        m_streamVisible = false;
    }
    template<class Predicate>
    void evictMeshes(Predicate evict) {
        std::erase_if(m_chunks, [&](const auto &entry) {
            if (!evict(entry)) return false;
            const auto &mesh = entry.first;
            bool lastOwner = true;
            if (mesh->surfaceGeometry) {
                auto it = m_surfaceSources.find(mesh->surfaceGeometry.get());
                std::erase(it->second, &entry.second);
                lastOwner = it->second.empty();
                if (lastOwner) m_surfaceSources.erase(it);
            }
            m_residentBytes -= lastOwner ? meshGpuBytes(*mesh) : mesh->surfaceColorBytes();
            return true;
        });
    }
    uint64_t uploadCost(const wb::MeshPtr &src) const {
        return residentGeometry(src) ? src->surfaceColorBytes() : meshGpuBytes(*src);
    }
    // Mark the existing resident entry directly. A separate ordered set of all
    // terrain tiles used to allocate and free thousands of nodes on every turn.
    bool retain(const wb::MeshPtr &src) {
        auto it = m_chunks.find(src);
        if (it == m_chunks.end()) return false;
        it->second.retainedFrame = m_residencyFrame;
        return true;
    }
    bool upload(const wb::MeshPtr &src, QRhiResourceUpdateBatch *updates) {
        if (m_streamVisible) {
            if (!retain(src)) m_missing.insert(src);
            return true; // Resolved before drawing or looking up buffers.
        }
        if (m_allocationFailed) return false;
        if (uploadNow(src, updates)) return true;
        m_allocationFailed = true;
        return false;
    }
    bool uploadNow(const wb::MeshPtr &src, QRhiResourceUpdateBatch *updates) {
        if (retain(src))
            return true;
        GpuChunk dst;
        dst.retainedFrame = m_residencyFrame;
        auto vertices = [&](const std::vector<wb::Vertex> &data, std::shared_ptr<QRhiBuffer> &buffer,
                            int &count) -> bool {
            count = int(data.size());
            if (!count)
                return true;
            const auto bytes = quint32(data.size() * sizeof(wb::Vertex));
            buffer.reset(rhi()->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, bytes));
            return buffer->create();
        };
        const auto *geometry = residentGeometry(src);
        if (geometry) {
            dst.opaque = geometry->opaque;
            dst.transparent = geometry->transparent;
            dst.water = geometry->water;
            dst.indices = geometry->indices;
            dst.opaqueCount = geometry->opaqueCount;
            dst.transparentCount = geometry->transparentCount;
            dst.waterCount = geometry->waterCount;
        } else if (!vertices(src->opaque, dst.opaque, dst.opaqueCount) ||
                   !vertices(src->transparent, dst.transparent, dst.transparentCount) ||
                   !vertices(src->water, dst.water, dst.waterCount))
            return false;
        if (geometry) dst.pools=geometry->pools;
        else if (dst.waterCount) dst.cachePools(src->water);
        dst.indexCount = int(src->opaqueIndices.size());
        if (dst.indexCount && !geometry) {
            const auto bytes = quint32(src->gpuIndexBytes());
            dst.indices.reset(rhi()->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer, bytes));
            if (!dst.indices->create())
                return false;
        }
        if (!src->surfaceColors.isNull()) {
            dst.colors.reset(rhi()->newTexture(QRhiTexture::RGBA8, src->surfaceColors.size(), 1,
                                               QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips));
            if (!dst.colors->create())
                return false;
            dst.colorBytes = src->surfaceColorBytes();
            dst.mainBindings =
                bindings(m_uniform.get(), dst.colors.get(), m_surfaceSampler.get(), true, false);
            dst.reflectionBindings =
                bindings(m_reflectionUniform.get(), dst.colors.get(), m_surfaceSampler.get(), true, false);
            if (!dst.mainBindings || !dst.reflectionBindings)
                return false;
        }
        // Allocate everything before queuing any writes: a failed allocation must
        // not leave an update batch referencing destroyed partial resources.
        auto write = [&](const auto &data, QRhiBuffer *buffer) {
            if (!buffer)
                return;
            const auto bytes = quint32(data.size() * sizeof(data[0]));
            updates->uploadStaticBuffer(buffer, 0, bytes, data.data());
            m_uploadBytes += bytes;
        };
        if (!geometry) {
            write(src->opaque, dst.opaque.get());
            write(src->transparent, dst.transparent.get());
            write(src->water, dst.water.get());
            if (dst.indexCount && wb::ChunkMesh::shortIndices(src->opaque.size())) {
                m_shortIndices.assign(src->opaqueIndices.begin(), src->opaqueIndices.end());
                write(m_shortIndices, dst.indices.get());
            } else {
                write(src->opaqueIndices, dst.indices.get());
            }
        }
        if (dst.colors) {
            updates->uploadTexture(dst.colors.get(), src->surfaceColors);
            if (src->surfaceColors.width() > 1 || src->surfaceColors.height() > 1)
                updates->generateMips(dst.colors.get());
            m_uploadBytes += src->surfaceColors.sizeInBytes();
        }
        auto it = m_chunks.emplace(src, std::move(dst)).first;
        m_residentBytes += geometry ? src->surfaceColorBytes() : meshGpuBytes(*src);
        if (src->surfaceGeometry)
            m_surfaceSources[src->surfaceGeometry.get()].push_back(&it->second);
        return true;
    }
    // Both ranges contain unique, non-resident meshes.
    template<class MeshRange>
    uint64_t peakMeshBytes(const MeshRange &incoming) const {
        uint64_t peak = m_residentBytes;
        std::set<const char *> geometry;
        for (const auto &mesh : incoming) {
            const bool shared = mesh->surfaceGeometry &&
                (residentGeometry(mesh) || !geometry.insert(mesh->surfaceGeometry.get()).second);
            peak += shared ? mesh->surfaceColorBytes() : meshGpuBytes(*mesh);
        }
        return peak;
    }
    // Do not start any render pass for a partial view. Qt retains the last
    // complete color while we transfer the requested working set in batches.
    void holdFrame(QRhiCommandBuffer *cb, QRhiResourceUpdateBatch *updates, bool failed) {
        // Queued resources are already in m_chunks. Discarding the batch here
        // would leave those buffers uninitialized on retry.
        cb->resourceUpdate(updates);
        m_shadowReady = m_reflectionReady = false;
        if (m_metrics) {
            m_metrics->uploadFailed = failed;
            m_metrics->uploadPending = !failed;
            m_metrics->uploadKiB = int(m_uploadBytes / 1024);
        }
        if (!failed) update();
    }
    bool resolveUploads(QRhiCommandBuffer *cb, QRhiResourceUpdateBatch *updates) {
        if (m_allocationFailed) {
            // Drop speculative uploads and try again with the visible set.
            m_stagingScene.reset();
            m_stageMeshes.clear();
            m_stagePins.clear();
            m_streamVisible = true;
            holdFrame(cb, updates, false);
            return false;
        }
        if (!m_streamVisible || m_missing.empty()) return true;
        auto peak = peakMeshBytes(m_missing);
        if (peak > m_meshBudget || !m_failedUpload.expired()) {
            // No pending writes target these old buffers. Preserve off-camera
            // meshes for the return flight whenever the working set fits.
            evictMeshes([&](const auto &entry) {
                return entry.second.retainedFrame != m_residencyFrame;
            });
            peak = peakMeshBytes(m_missing);
        }
        if (peak > m_meshBudget) {
            if (m_metrics) m_metrics->uploadPeakBytes = peak;
            holdFrame(cb, updates, true);
            return false;
        }
        QElapsedTimer elapsed;
        elapsed.start();
        const auto start = m_uploadBytes;
        for (const auto &mesh : m_missing) {
            if (m_uploadBytes > start &&
                (m_uploadBytes - start + uploadCost(mesh) > UploadBatch || elapsed.elapsed() >= 4)) {
                holdFrame(cb, updates, false);
                return false;
            }
            if ((mesh == m_failedUpload.lock() && m_residentBytes >= m_failedBytes) ||
                !uploadNow(mesh, updates)) {
                m_failedUpload = mesh;
                m_failedBytes = m_residentBytes;
                holdFrame(cb, updates, true);
                return false;
            }
        }
        m_missing.clear();
        m_failedUpload.reset();
        return true;
    }
    uint64_t meshBudget() {
        void *device = nullptr;
#ifdef Q_OS_WIN
        if (rhi()->backend() == QRhi::D3D11)
            device = static_cast<const QRhiD3D11NativeHandles *>(rhi()->nativeHandles())->dev;
#endif
        const uint64_t budget = wb::graphicsMemoryBudget(device);
        // Only lower the actual adapter limit for the pressure regression.
        const int testLimit = qEnvironmentVariableIntValue("WB_TEST_MESH_BUDGET_MIB");
        return testLimit > 0 ? std::min(budget, uint64_t(testLimit) << 20) : budget;
    }
    void stageScene(QRhiResourceUpdateBatch *updates) {
        m_missing.clear();
        m_allocationFailed = false;
        // Supersede an unfinished upload on undo/redo or a final commit.
        // Camera-only cutouts share a source revision. Let continuous brush
        // previews finish while the user edits to avoid starving the display.
        if (m_stagingScene && (!m_requestedScene || m_requestedScene == m_scene ||
            m_stagingScene->epoch != m_requestedScene->epoch ||
            (!m_requestedScene->provisional && (m_stagingScene->provisional ||
                (!m_editingSurface && m_stagingScene->sourceRevision!=m_requestedScene->sourceRevision))))) {
            m_stagingScene.reset();
            m_stageMeshes.clear();
        }
        if (m_metrics && m_uploadRetry != m_metrics->uploadRetry.load()) {
            m_uploadRetry = m_metrics->uploadRetry.load();
            m_failedUpload.reset();
            m_meshBudget = meshBudget();
            m_metrics->gpuBudgetBytes = m_meshBudget;
        }
        if (!m_meshBudget) {
            m_meshBudget = meshBudget();
            if (m_metrics) m_metrics->gpuBudgetBytes = m_meshBudget;
        }
        if (!m_stagingScene && m_requestedScene && m_requestedScene != m_scene) {
            m_stagingScene = m_requestedScene;
            m_failedUpload.reset();
            m_stagePins.clear();
            m_stageCursor = 0;
            m_stageMeshes.clear();
#ifdef Q_OS_WIN
            m_upcoming.clear();
            const bool preload = m_enablePresentation && m_interop.available() && m_scene &&
                m_scene->epoch == m_stagingScene->epoch &&
                m_scene->sourceRevision == m_stagingScene->sourceRevision && m_interop.stats().completeCopies;
#endif
            auto add = [&](const wb::MeshPtr &mesh) {
                if (mesh && m_stagePins.insert(mesh).second && !m_chunks.contains(mesh))
                    m_stageMeshes.push_back(mesh);
            };
            for (const auto &mesh : m_stagingScene->chunks)
                add(mesh);
            for (const auto &tile : m_stagingScene->farTiles)
                add(tile.mesh);
#ifdef Q_OS_WIN
            if (preload) {
                for (const auto &mesh : m_stageMeshes) {
                    if (m_upcoming.size() == 96) {
                        m_upcoming.clear();
                        break;
                    }
                    m_upcoming.push_back(mesh);
                }
            }
#endif
            // A moving exact cutout does not evict unchanged object buffers.
            // Reuse the deduplicated set, including when reuploading after an
            // atlas or shadow quality change.
            if (m_residentObjects==m_stagingScene->objectBuffers) {
                for (const auto &mesh:m_sceneMeshes)add(mesh);
            } else {
                for (const auto &object : m_stagingScene->objects) {
                    add(object.mesh);
                    for (const auto &lod : object.lods)add(lod);
                }
                for (const auto &cluster : m_stagingScene->clusters)add(cluster.mesh);
            }
            const auto peak = peakMeshBytes(m_stageMeshes);
            m_meshBudget = meshBudget();
            if (m_metrics) {
                m_metrics->gpuBudgetBytes = m_meshBudget;
                m_metrics->uploadPeakBytes = peak;
            }
            m_streamVisible = peak > m_meshBudget;
            if (m_streamVisible) {
                m_scene = std::move(m_stagingScene);
                m_stageMeshes.clear();
                m_shadowReady = m_reflectionReady = false;
            }
        }
        if (m_stagingScene) {
            QElapsedTimer elapsed;
            elapsed.start();
            const size_t startBytes = m_uploadBytes;
            // An exact replacement for a large gesture often spans hundreds
            // of patches. Let fast devices transfer more before yielding, with
            // the same time slice, memory budget and atomic presentation.
            const bool settling = m_scene && m_scene->provisional && !m_stagingScene->provisional &&
                !m_editingSurface && !m_navigating && m_scene->epoch == m_stagingScene->epoch &&
                m_stageMeshes.size() >= 64;
            size_t batchLimit = settling ? 3 * UploadBatch : UploadBatch;
#ifdef Q_OS_WIN
            if (m_enablePresentation && !m_upcoming.empty()) batchLimit /= 2;
#endif
            while (m_stageCursor < m_stageMeshes.size()) {
                const auto &mesh = m_stageMeshes[m_stageCursor];
                if (m_uploadBytes > startBytes &&
                    (m_uploadBytes - startBytes + uploadCost(mesh) > batchLimit ||
                     elapsed.elapsed() >= 4))
                    break;
                if (!uploadNow(mesh, updates)) {
                    // This may be an unused LOD. Submit the batch before
                    // evicting anything and retry with only the current view.
                    m_allocationFailed = true;
                    m_scene = std::move(m_stagingScene);
                    m_stageMeshes.clear();
                    break;
                }
                ++m_stageCursor;
            }
            if (m_stagingScene && m_stageCursor == m_stageMeshes.size()) {
                // All cutouts and their replacement chunks become drawable in
                // one frame, after this batch's resource writes are submitted.
                m_scene = m_stagingScene;
                m_stagingScene.reset();
                m_stageMeshes.clear();
            }
        }
#ifdef Q_OS_WIN
        if (!m_stagingScene) m_upcoming.clear();
#endif
        if (!m_stagingScene) m_stagePins.clear();
        if (m_metrics && m_scene != m_requestedScene) m_metrics->uploadPending = true;
        if (m_requestedScene && m_scene != m_requestedScene) update();
    }
    void draw(QRhiCommandBuffer *cb, QRhiBuffer *v, int count, QRhiBuffer *indices = nullptr,
              int indexCount = 0, InstanceRange instances = {0, 1}) {
        if (!v || !count)
            return;
        const QRhiCommandBuffer::VertexInput input[] = {{v, 0}, {m_instances.get(), instances.offset}};
        if (indices && indexCount) {
            cb->setVertexInput(0, 2, input, indices, 0, wb::ChunkMesh::shortIndices(size_t(count))
                ? QRhiCommandBuffer::IndexUInt16 : QRhiCommandBuffer::IndexUInt32);
            cb->drawIndexed(indexCount, instances.count);
        } else {
            cb->setVertexInput(0, 2, input);
            cb->draw(count, instances.count);
        }
        ++m_draws;
    }
    void viewport(QRhiCommandBuffer *cb, QRhiRenderTarget *rt) {
        const auto size = rt->pixelSize();
        cb->setViewport({0, 0, float(size.width()), float(size.height())});
    }
    void render(QRhiCommandBuffer *cb) override {
        QElapsedTimer timer;
        timer.start();
        m_uploadBytes = 0;
        ++m_residencyFrame;
        m_draws = 0;
        prepareScenePass();
        auto *updates = rhi()->nextResourceUpdateBatch();
        std::array<float,24> post{};
        if (m_post) {
            const auto size=m_post->size;
            post={m_shutter,rhi()->isYUpInFramebuffer()?1.f:-1.f,
                            float(m_blurStrength)*.085f,m_screenGI && m_environment.enabled ? 1.f : 0.f,
                            1.f/size.width(),1.f/size.height(),float(size.width())/size.height(),0};
            std::memcpy(post.data()+8,m_reproject.constData(),64);
            updates->updateDynamicBuffer(m_postUniform.get(),0,sizeof(post),post.data());
        }
        if (!m_whiteReady) {
            updates->uploadTexture(m_white.get(), wb::whiteAtlas());
            m_whiteReady = true;
        }
        if (!m_skyTextureReady || m_uploadedSkyTexturePath != m_skyTexturePath) {
            constexpr QSize SkySize(2048, 1024);
            QImage image;
            QString error;
            image = wb::loadSkyImage(m_skyTexturePath, error);
            const bool valid = !image.isNull();
            if (valid)
                image = image.scaled(SkySize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            else {
                image = QImage(SkySize, QImage::Format_RGBA32FPx4);
                image.fill(QColor("#6d86a4"));
            }
            const QByteArray pixels(reinterpret_cast<const char *>(image.constBits()), image.sizeInBytes());
            updates->uploadTexture(m_skyTexture.get(),
                                   QRhiTextureUploadDescription({QRhiTextureUploadEntry(
                                       0, 0, QRhiTextureSubresourceUploadDescription(pixels))}));
#ifdef Q_OS_WIN
            if (m_interop.requested()) m_interopSky = valid ? image : QImage{};
#endif
            m_skyTextureReady = true;
            m_skyTextureValid = valid;
            m_uploadedSkyTexturePath = m_skyTexturePath;
        }
        const auto assets = m_scene ? m_scene->assets : std::shared_ptr<const wb::AssetLibrary>{};
        if (!m_textureReady || assets != m_uploadedAssets) {
            const QImage image = assets ? assets->atlas : wb::whiteAtlas();
            m_atlas.reset(rhi()->newTexture(QRhiTexture::RGBA8, image.size(), 1,
                                            QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips));
            if (!m_atlas->create())
                qFatal("Unable to allocate atlas");
            clearResidents();
            atlasBindings();
            updates->uploadTexture(m_atlas.get(), image);
            if (image.width() > 1)
                updates->generateMips(m_atlas.get());
            m_uploadedAssets = assets;
            m_textureReady = true;
        }
        const std::array<int, 2> sizes{1024 << m_shadowQuality, 512 << m_shadowQuality};
        if (sizes != m_shadowSizes) {
            clearResidents();
            m_stagingScene.reset();
            m_stageMeshes.clear();
            m_shadowReady = m_reflectionReady = false;
            m_shadowSizes = sizes;
            for (int i = 0; i < 2; ++i)
                m_shadows[i].create(rhi(), QSize(sizes[i], sizes[i]), QRhiTexture::R32F);
            atlasBindings();
            bindWater();
            for (int i = 0; i < 2; ++i)
                m_shadowSurfaceBindings[i] =
                    bindings(m_shadowUniform[i].get(), m_white.get(), m_nearest.get(), false);
        }
        stageScene(updates);
        uploadSeaMask(updates);
        if (m_tintDirty) {
            updates->uploadTexture(m_tintTexture.get(),QRhiTextureUploadDescription({QRhiTextureUploadEntry(
                0,0,QRhiTextureSubresourceUploadDescription(m_tintImage))}));
            m_uploadBytes+=m_tintImage.sizeInBytes();
            m_tintDirty=false;
        }
        if (m_buildingCommit && m_scene && m_scene->sourceRevision >= m_buildingCommit)
            m_buildingMesh.reset();
        if (m_ghostCommit && m_scene && m_scene->sourceRevision >= m_ghostCommit)
            m_ghost.reset();
        const bool seaPreview = m_scene && (m_seaEditing || m_desiredSea != m_scene->seaSurface);
        if (seaPreview) {
            if (!m_seaPreview || m_previewArea != m_scene->worldArea ||
                m_previewPartitions != m_scene->partitions || m_seaPreview->lower.y() != m_desiredSea) {
                m_seaPreview = wb::buildSeaPreview(*m_scene,m_desiredSea);
                m_previewPartitions = m_scene->partitions;
                m_previewArea = m_scene->worldArea;
                m_reflectionReady = false;
            }
        } else if (m_seaPreview) {
            m_seaPreview.reset();
            m_previewPartitions.reset();
            m_reflectionReady = false;
        }
        wb::MeshPtr selected;
        QMatrix4x4 selectedTransform;
        std::vector<std::pair<wb::MeshPtr, QMatrix4x4>> extraSelections, copies;
        const bool replaceScene = m_buildingMesh && !m_additive;
        // Match pending placements against the displayed GPU snapshot, not the
        // CPU snapshot, which may be several upload batches ahead.
        QMultiHash<QString, wb::AssetPreset> pending;
        // A matching ordered ID list proves there are no unpublished copies.
        // In steady state skip building the two maps and scanning all PCG objects.
        if (m_scene && !m_builderActive && !m_presets.empty() &&
            !std::equal(m_presets.begin(), m_presets.end(), m_scene->creation.presets.begin(),
                        m_scene->creation.presets.end(), [](const auto &a, const auto &b) { return a.id == b.id; })) {
            QSet<QString> published;
            for (const auto &p : m_scene->creation.presets) published.insert(p.id);
            QHash<QString, QString> sources;
            for (const auto &object : m_scene->objects)
                if (object.ownerId == object.placement.id &&
                    (!sources.contains(object.placement.assetId) || m_selectedIds.contains(object.ownerId)))
                    sources.insert(object.placement.assetId, object.ownerId);
            for (const auto &p : m_presets)
                if (p.enabled && !published.contains(p.id) && sources.contains(p.assetId))
                    pending.insert(sources.value(p.assetId), p);
        }
        const bool samplesMoved = m_motion.resolve(m_scene.get());
        m_objectTransforms.swap(m_lastObjectTransforms);
        m_objectTransforms.clear();
        bool livePlacement = m_builderActive || m_buildingMesh || m_ghost || m_motion.active() ||
                             !m_duplicateOffset.isNull() || !pending.isEmpty();
        int objectTriangles = 0, objectLods = 0;
        int batches = 0;
        struct Batch { wb::MeshPtr mesh; std::vector<QVector3D> offsets; };
        std::unordered_map<const wb::ChunkMesh *, Batch> scatter;
        const float projectionScale=renderTarget()->pixelSize().height()*.866f;
        const bool needsSelectionCheck=!m_selectedIds.isEmpty() || !pending.isEmpty();
        const QRectF fullDetail=m_scene?QRectF(m_scene->exactArea):QRectF{};
        std::vector<bool> grouped(m_scene && !m_scene->clusters.empty() ? m_scene->objects.size() : 0);
        if (m_scene && !m_inspection)
            for (const auto &cluster : m_scene->clusters) {
                if (grouped[cluster.members.front()])
                    continue;
                const auto &mesh = cluster.mesh;
                const auto &first = m_scene->objects[cluster.members.front()];
                if ((!m_duplicateOffset.isNull() && m_selectedIds.contains(first.ownerId)) ||
                    (m_motion.active() && first.ownerId != first.placement.id &&
                     std::any_of(cluster.members.begin(), cluster.members.end(), [&](auto i) {
                         return !m_motion.offset(m_scene->objects[i]).isNull();
                     }))) continue;
                auto transform = objectTransform(first);
                if (!transform.isIdentity())
                    continue; // Direct structure transforms use individual meshes.
                const QRectF footprint(mesh->lower.x(), mesh->lower.z(), mesh->upper.x() - mesh->lower.x(),
                                       mesh->upper.z() - mesh->lower.z());
                if (footprint.intersects(QRectF(m_scene->exactArea)))
                    continue;
                const float distance = std::max(1.f, (mesh->center - m_camera).length() -
                                                         (mesh->upper - mesh->lower).length() * .5f);
                const float pixels = projectionScale / distance;
                if (distance < 80.f || mesh->surfaceError * pixels > std::clamp(distance / 120.f, 1.5f, 5.f))
                    continue;
                if (needsSelectionCheck && std::any_of(cluster.members.begin(), cluster.members.end(), [&](auto i) {
                        return m_selectedIds.contains(m_scene->objects[i].placement.id) ||
                               pending.contains(m_scene->objects[i].ownerId);
                    }))
                    continue;
                for (auto i : cluster.members)
                    grouped[i] = true;
                m_objectTransforms[mesh] = transform;
                objectTriangles += int(mesh->opaqueIndices.size() / 3);
                objectLods += int(cluster.members.size());
                ++batches;
            }
        if (m_scene && !replaceScene)
            for (size_t i = 0; i < m_scene->objects.size(); ++i) {
                if (!grouped.empty() && grouped[i])
                    continue;
                const auto &object = m_scene->objects[i];
                const auto offset = object.instanced ? object.meshOffset + m_motion.offset(object) : object.meshOffset;
                QMatrix4x4 transform = object.instanced ? QMatrix4x4{} : objectTransform(object);
                // The common case is a pure mesh offset. Test before adding
                // the offset so QMatrix4x4 can use its identity flag.
                const bool translated = transform.isIdentity();
                livePlacement |= !translated;
                if (!object.instanced) transform.translate(object.meshOffset);
                const auto *chosen = &object.mesh;
                const auto &original = object.mesh;
                QVector3D lo, hi;
                if (translated) {
                    lo = original->lower + offset;
                    hi = original->upper + offset;
                } else {
                    // Use the closest point on each transformed section, including tilted instances.
                    lo = QVector3D(1e9f, 1e9f, 1e9f);
                    hi = -lo;
                    for (float x : {original->lower.x(), original->upper.x()})
                        for (float y : {original->lower.y(), original->upper.y()})
                            for (float z : {original->lower.z(), original->upper.z()}) {
                                const auto corner = transform.map(QVector3D(x, y, z));
                                for (int axis = 0; axis < 3; ++axis) {
                                    lo[axis] = std::min(lo[axis], corner[axis]);
                                    hi[axis] = std::max(hi[axis], corner[axis]);
                                }
                            }
                }
                QVector3D nearest;
                for (int axis = 0; axis < 3; ++axis)
                    nearest[axis] = std::clamp(m_camera[axis], lo[axis], hi[axis]);
                const float distance = std::max(1.f, (nearest - m_camera).length());
                const float pixels = projectionScale / distance;
                const bool exact = m_inspection || (!fullDetail.isEmpty() &&
                    (distance<32.f || (lo.x()<fullDetail.right() && hi.x()>fullDetail.left() &&
                                       lo.z()<fullDetail.bottom() && hi.z()>fullDetail.top())));
                const float scaling = translated ? 1.f : std::max({transform.column(0).toVector3D().length(),
                                                transform.column(1).toVector3D().length(),
                                                transform.column(2).toVector3D().length()});
                if (!exact && !object.lods.empty()) {
                    chosen = &object.lods.front();
                    for (const auto &lod : object.lods)
                        if (lod->surfaceError * pixels * scaling < std::clamp(distance / 120.f, 1.5f, 5.f))
                            chosen = &lod;
                }
                const auto &mesh = *chosen;
                objectTriangles += int(mesh->opaqueIndices.empty() ? mesh->opaque.size() / 3
                                                                   : mesh->opaqueIndices.size() / 3);
                objectTriangles += int((mesh->transparent.size() + mesh->water.size()) / 3);
                objectLods += mesh != object.mesh;
                if (object.instanced) {
                    auto &batch = scatter[mesh.get()];
                    if (!batch.mesh) batch.mesh = mesh;
                    batch.offsets.push_back(offset);
                    if (!m_duplicateOffset.isNull() && m_selectedIds.contains(object.ownerId))
                        batch.offsets.push_back(offset + m_duplicateOffset);
                    continue;
                }
                // Submit the same vertex/index buffers twice, with independent transforms.
                QMatrix4x4 outline;
                outline.translate(m_duplicateOffset);
                outline *= transform;
                if (!m_duplicateOffset.isNull() && m_selectedIds.contains(object.ownerId) &&
                    wb::visibleMesh(*mesh, m_matrix * outline))
                    copies.emplace_back(mesh, outline);
                if (object.ownerId == object.placement.id) {
                    const auto range = pending.equal_range(object.ownerId);
                    for (auto it = range.first; it != range.second; ++it) {
                        const auto pose = placementMatrix(it.value()) * placementMatrix(object.placement).inverted();
                        if (!wb::visibleMesh(*mesh, m_matrix * pose)) continue;
                        copies.emplace_back(mesh, pose);
                        if (m_selectedIds.contains(it.value().id))
                            extraSelections.emplace_back(mesh, pose);
                    }
                }
                if (object.ownerId == object.placement.id &&
                    (m_selectedIds.contains(object.ownerId) || object.ownerId == m_selectedId) &&
                    wb::visibleMesh(*mesh, m_matrix * outline)) {
                    if (!selected && object.ownerId == m_selectedId) {
                        selected = mesh;
                        selectedTransform = outline;
                    } else {
                        extraSelections.emplace_back(mesh, outline);
                    }
                }
                m_objectTransforms[mesh] = transform;
            }
        if (m_proxy && m_proxyTransform && !selected) {
            selected = m_proxy;
            selectedTransform = *m_proxyTransform;
        }
        if (selected && !wb::visibleMesh(*selected, m_matrix * selectedTransform))
            selected.reset();
        if (m_buildingMesh) {
            if (replaceScene) m_objectTransforms.clear();
            if (m_buildingTiles.empty())
                m_objectTransforms[m_buildingMesh] = m_buildingMatrix;
            else
                for (const auto &tile : m_buildingTiles)
                    m_objectTransforms[tile] = m_buildingMatrix;
            selected.reset();
        }
        if (m_builderActive) {
            selected = m_buildingMesh ? wb::MeshPtr{} : m_builderSelection;
            selectedTransform = m_builderSelectionMatrix;
        }
        if (m_builderActive || m_buildingMesh)
            extraSelections.clear();
        if (!selected && !extraSelections.empty()) {
            selected = extraSelections.back().first;
            selectedTransform = extraSelections.back().second;
            extraSelections.pop_back();
        }
        if (m_ghost)
            m_objectTransforms[m_ghost] = m_ghostMatrix;
        const bool movedObjects = samplesMoved || m_objectTransforms != m_lastObjectTransforms;
        m_lastObjectTransforms.clear();
        const bool shadows = m_scene && m_environment.enabled && m_environment.sun && m_environment.shadows &&
                             m_environment.sunIntensity > 0;
        if (movedObjects) {
            m_reflectionReady = false;
            if (!shadows) m_shadowReady = false;
        }
        const bool editingPlacement = livePlacement || m_hadLivePlacement;
        m_hadLivePlacement = livePlacement;
        bool visibleWater = m_environment.water && m_seaPreview && !m_seaPreview->water.empty() &&
                            wb::visibleMesh(*m_seaPreview,m_matrix);
        if (m_scene && m_environment.water) {
            auto wet = [&](const wb::MeshPtr &mesh) {
                return mesh && !mesh->water.empty() && wb::visibleMesh(*mesh, m_matrix);
            };
            visibleWater = visibleWater || (!m_seaPreview &&
                (std::any_of(m_scene->chunks.begin(),m_scene->chunks.end(),wet) ||
                 std::any_of(m_scene->farTiles.begin(),m_scene->farTiles.end(),[&](const auto &tile){return wet(tile.mesh);}))) ||
                std::any_of(m_objectTransforms.begin(),m_objectTransforms.end(),[&](const auto &item){
                    return !item.first->water.empty() && wb::visibleMesh(*item.first,m_matrix*item.second);
                });
        }
        if (visibleWater && m_environment.waterReflections) m_mirrorPlane=visiblePlane();
        else {m_planeMisses=0;m_mirrorPlane=seaSurface();}
        const bool reflection =
            visibleWater && m_environment.waterReflections && m_camera.y() > m_mirrorPlane + .05f;
        // Effect keys must not keep a previous project's entire CPU scene
        // alive when the next project has no visible water or disables shadows.
        if (!reflection && m_reflectedScene != m_scene) {
            m_reflectedScene.reset();
            m_reflectionReady = false;
        }
        if (!shadows && m_shadowScene != m_scene) {
            m_shadowScene.reset();
            m_shadowReady = false;
            m_deferredFarShadow = false;
        }
        std::array<ShadowView, 2> shadowViews{};
        bool updateShadow = false;
        std::array<bool, 2> updateCascades{};
        if (shadows) {
            // Close to a mountain, intersecting the view ray with sea level
            // pushes the near cascade hundreds of blocks away on every turn.
            // Keep it centred over the player. Blend back to the projected
            // footprint when climbing to an overview, without a mode switch.
            const auto forward=m_skyRays.column(3).toVector3D().normalized();
            const float aerial=std::clamp((m_groundClearance-48.f)/80.f,0.f,1.f);
            const float distance=aerial*std::clamp(
                (m_camera.y()-seaSurface())/std::max(.1f,-forward.y()),64.f,20000.f);
            const auto focus=m_camera+forward*distance;
            const float radius = std::clamp(distance * .65f, 192.f, 4096.f);
            // Keep a padded receiver box in world space. Small turns and steps
            // reuse the same near shadow map instead of moving every texel.
            const QRectF receiver(focus.x() - radius, focus.z() - radius, 2*radius, 2*radius);
            if (!m_shadowReady || !m_shadowFootprint.contains(receiver) ||
                m_shadowFootprint.width() > 2.6f * radius) {
                const float margin = radius * .10f;
                m_shadowFootprint = receiver.adjusted(-margin,-margin,margin,margin);
            }
            shadowViews[0] = lightView(m_shadowFootprint, m_shadowSizes[0]);
            shadowViews[1] = lightView(QRectF(m_scene->worldArea), m_shadowSizes[1]);
            // On large maps the far cascade covers the entire world. Streaming
            // the camera cutout and switching object LODs do not move casters.
            // Keep the near pass exact and reconcile the far pass once at rest.
            const bool geometryChanged = movedObjects || m_shadowScene != m_scene;
            // Keep the previous far cascade while manipulating a large
            // scene. Reconcile it on the first settled frame.
            const bool deferEdit = (m_editingSurface || m_scene->provisional) &&
                !m_builderActive && !m_inspection && m_shadowScene &&
                std::max(m_scene->worldArea.width(),m_scene->worldArea.height())>=2048 &&
                m_shadowScene->epoch==m_scene->epoch && m_shadowScene->worldArea==m_scene->worldArea &&
                m_shadowScene->partitions==m_scene->partitions && m_shadowScene->assets==m_scene->assets;
            const bool canDeferFar = m_navigating && !editingPlacement && !m_inspection &&
                std::max(m_scene->worldArea.width(), m_scene->worldArea.height()) >= 2048 &&
                m_shadowScene && !m_shadowScene->provisional && !m_scene->provisional &&
                m_shadowScene->epoch == m_scene->epoch &&
                m_shadowScene->sourceRevision == m_scene->sourceRevision &&
                m_shadowScene->worldArea == m_scene->worldArea &&
                m_shadowScene->partitions == m_scene->partitions &&
                m_shadowScene->generated == m_scene->generated &&
                m_shadowScene->assets == m_scene->assets &&
                m_shadowScene->objectBuffers == m_scene->objectBuffers;
            const bool lightChanged = !m_shadowReady || m_shadowSun != m_environment.sunDirection();
            for (int i = 0; i < 2; ++i) {
                const bool refresh = i == 0 ? geometryChanged
                                            : !deferEdit && !canDeferFar && (geometryChanged || m_deferredFarShadow);
                updateCascades[i] = lightChanged || refresh || m_shadowView[i] != shadowViews[i].view;
                updateShadow |= updateCascades[i];
                m_shadowView[i] = shadowViews[i].view;
                m_shadowSample[i] = textureMatrix(m_shadowView[i]);
                const auto lightMvp = rhi()->clipSpaceCorrMatrix() * m_shadowView[i];
                updates->updateDynamicBuffer(m_shadowUniform[i].get(), 0, 64, lightMvp.constData());
            }
        }
        QMatrix4x4 reflectedView;
        QVector3D reflectedCamera = m_camera;
        if (m_scene) {
            QMatrix4x4 mirror;
            mirror.translate(0, 2 * m_mirrorPlane, 0);
            mirror.scale(1, -1, 1);
            reflectedView = m_matrix * mirror;
            reflectedCamera.setY(2 * m_mirrorPlane - m_camera.y());
        }
        // An aerial marker view sees thousands of tiles twice. For one
        // small camera step the previous planar projection is still valid
        // in world space. Keep its matrix with the texture, not the new eye.
        // A new surface, sun, plane or camera cut always renders immediately.
        const auto direction=m_skyRays.column(3).toVector3D().normalized();
        const float altitude=m_camera.y()-m_mirrorPlane;
        const bool movedMirror=m_reflectedView!=reflectedView;
        const bool refreshMirror=!m_reflectionReady || m_reflectedScene!=m_scene ||
            m_reflectedEnvironment!=m_environment || updateShadow || m_mirrorPlane!=m_capturedPlane;
        m_reusedAerialMirror=reflection && !refreshMirror && movedMirror && !m_reusedAerialMirror &&
            m_navigating && m_tool==8 && !m_qtMirrorStale && altitude>2048.f && direction.y()<-.65f &&
            (m_camera-m_mirrorEye).lengthSquared()<altitude*altitude*.0001f &&
            QVector3D::dotProduct(direction,m_mirrorDirection)>.99984f;
        const bool updateReflection=reflection && (refreshMirror || (movedMirror && !m_reusedAerialMirror));
        if (updateReflection) {
            m_mirrorEye=m_camera;
            m_mirrorDirection=direction;
            m_capturedPlane=m_mirrorPlane;
            m_reflectedView = reflectedView;
            m_reflectionSample = textureMatrix(reflectedView);
            m_reflectionReady = true;
        }
        // A scene owns each LOD until it is replaced. Deduplicate once, not
        // once per frame for every tree and every LOD.
        if (!m_scene || m_residentObjects!=m_scene->objectBuffers) {
            m_residentObjects = m_scene ? m_scene->objectBuffers : nullptr;
            m_sceneMeshes.clear();
            if (m_scene) {
                for (const auto &object : m_scene->objects) {
                    m_sceneMeshes.insert(object.mesh);
                    m_sceneMeshes.insert(object.lods.begin(), object.lods.end());
                }
                for (const auto &cluster : m_scene->clusters)
                    m_sceneMeshes.insert(cluster.mesh);
            }
        }
        std::vector<wb::MeshPtr> visible, reflected, rayObjects;
        std::array<std::vector<wb::MeshPtr>, 2> casters;
#ifdef Q_OS_WIN
        const bool requestedInterop = m_interop.requested();
        const bool sharedEffects = requestedInterop && rhi()->backend() == QRhi::D3D11 &&
            (m_scene || m_buildingMesh || !m_objectTransforms.empty()) && matchSharedSize();
        const bool traceExtras = sharedEffects && m_interop.wantsRays();
        if (!sharedEffects && m_wasEligible) {
            // Force a new token even if the camera returns to its previous pose.
            m_wasEligible = false;
            ++m_sharedToken;
        }
        if (!sharedEffects && m_interop.available()) m_interop.poll();
#else
        constexpr bool sharedEffects = false, traceExtras = false;
#endif
        const bool collectMirror = updateReflection || ((sharedEffects || m_qtMirrorStale) && reflection);
        const bool staleShadow = m_qtShadowStale[0] || m_qtShadowStale[1];
        const bool collectShadow = updateShadow || ((sharedEffects || staleShadow) && shadows);
        auto isVisible = [&](const wb::MeshPtr &mesh, const QMatrix4x4 &view) {
            auto found = m_objectTransforms.find(mesh);
            return wb::visibleMesh(*mesh, found == m_objectTransforms.end() ? view : view * found->second);
        };
        // Include geometry behind the eye for specular rays even when the
        // user disabled both sunlight and the planar reflection pass.
        QMatrix4x4 rayVolume;
        if (traceExtras) {
            rayVolume.scale(1.f / 128.f);
            rayVolume.translate(-m_camera);
        }
        m_lights = {};
        const bool haze = m_environment.enabled && m_environment.atmosphere && m_environment.haze > 0;
        auto collect = [&](const wb::MeshPtr &mesh) {
            if (!mesh)
                return;
            if (haze && !mesh->emitters.empty()) {
                auto pose = m_objectTransforms.find(mesh);
                m_lights.add(*mesh,m_camera,pose == m_objectTransforms.end() ? QMatrix4x4{} : pose->second);
            }
            const bool mainVisible = isVisible(mesh, m_matrix);
            const bool reflectedVisible = collectMirror && isVisible(mesh, reflectedView);
            bool needed=mainVisible || reflectedVisible;
            std::array<bool,2> casts{};
            if (collectShadow && !mesh->opaque.empty())
                for (int i = 0; i < 2; ++i) {
                    casts[i]=(sharedEffects || m_qtShadowStale[i] || updateCascades[i]) && isVisible(mesh,m_shadowView[i]);
                    needed |= casts[i];
                }
            if (!needed) {
                const auto it = m_chunks.find(mesh);
                if (it != m_chunks.end()) it->second.cachedFrame = m_residencyFrame;
            } else if (!upload(mesh, updates)) return;
            if (mainVisible)
                visible.push_back(mesh);
            else if (traceExtras && !casts[0] && (!mesh->opaque.empty() || !mesh->transparent.empty()) &&
                     isVisible(mesh,rayVolume))
                rayObjects.push_back(mesh);
            if (reflectedVisible) reflected.push_back(mesh);
            if (collectShadow)
                for (int i = 0; i < 2; ++i)
                    if (casts[i]) casters[i].push_back(mesh);
        };
        if (m_scene && !replaceScene) {
            for (const auto &mesh : m_scene->chunks)
                collect(mesh);
            for (const auto &t : m_scene->farTiles)
                collect(t.mesh);
        }
        if (m_seaPreview && !m_seaPreview->water.empty())
            collect(m_seaPreview);
        for (const auto &[mesh, transform] : m_objectTransforms)
            collect(mesh);
        // Separate visibility lists keep off-camera casters and reflections.
        using Ranges = std::map<wb::MeshPtr, InstanceRange>;
        Ranges mainRuns, mirrorRuns, rayRuns;
        std::array<Ranges, 2> shadowRuns;
        std::vector<std::array<float, 3>> offsets(1, {0, 0, 0});
        auto gather = [&](const wb::MeshPtr &mesh, const auto &positions, const QMatrix4x4 &view,
                          Ranges &runs, auto &list) {
            auto first = offsets.size();
            // Identical instances only translate. Fold each box's support
            // vertex into the plane once per batch and pass.
            std::array<QVector4D, 6> planes;
            int j = 0;
            for (int axis = 0; axis < 3; ++axis)
                for (int sign : {-1,1}) {
                    auto plane = view.row(3) + view.row(axis) * float(sign);
                    float bias = plane.w();
                    for (int k = 0; k < 3; ++k)
                        bias += plane[k] * (plane[k] >= 0 ? mesh->upper[k] : mesh->lower[k]);
                    plane.setW(bias);
                    planes[j++] = plane;
                }
            for (const auto &p : positions) {
                bool visible = true;
                for (const auto &plane : planes)
                    if (p.x()*plane.x()+p.y()*plane.y()+p.z()*plane.z()+plane.w() < -.001f) {
                        visible = false;
                        break;
                    }
                if (visible) offsets.push_back({p.x(),p.y(),p.z()});
            }
            if (offsets.size() == first) return;
            runs.emplace(mesh, InstanceRange{quint32(first * 12), quint32(offsets.size() - first)});
            list.push_back(mesh);
        };
        for (const auto &[key, batch] : scatter) {
            const auto &[mesh,positions] = batch;
            if (haze && !mesh->emitters.empty())
                for (const auto &offset : positions) {
                    QMatrix4x4 pose;
                    pose.translate(offset);
                    m_lights.add(*mesh,m_camera,pose);
                }
            const auto firstOffset = offsets.size();
            gather(mesh, positions, m_matrix, mainRuns, visible);
            if (traceExtras && (!mesh->opaque.empty() || !mesh->transparent.empty()))
                gather(mesh, positions, rayVolume, rayRuns, rayObjects);
            if (collectMirror) gather(mesh, positions, reflectedView, mirrorRuns, reflected);
            for (int i = 0; i < 2; ++i)
                if (collectShadow && (sharedEffects || m_qtShadowStale[i] || updateCascades[i])) gather(mesh, positions, m_shadowView[i], shadowRuns[i], casters[i]);
            if (offsets.size() != firstOffset) upload(mesh, updates);
        }
        batches += int(mainRuns.size());
        if (offsets.size() > size_t(std::numeric_limits<int>::max()) / 12) {
            holdFrame(cb, updates, true);
            return;
        }
        const int instanceBytes = int(offsets.size() * 12);
        if (!m_instances || m_instances->size() < instanceBytes) {
            auto buffer = std::unique_ptr<QRhiBuffer>(rhi()->newBuffer(
                QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer,
                std::max(4096u, quint32(instanceBytes) * 2u)));
            if (!buffer->create()) {
                // Growth headroom is optional. Try the exact size first.
                buffer->setSize(quint32(instanceBytes));
                if (!buffer->create()) {
                    holdFrame(cb, updates, true);
                    return;
                }
            }
            m_instances = std::move(buffer);
        }
        auto runFor = [](const Ranges &runs, const wb::MeshPtr &mesh) {
            auto it = runs.find(mesh);
            return it == runs.end() ? InstanceRange{} : it->second;
        };
        std::erase_if(copies, [&](const auto &copy) { return !upload(copy.first, updates); });
        if (m_metrics) m_metrics->previewCopies = int(copies.size()) + (m_additive && m_buildingMesh ? 1 : 0);
        if (selected && !upload(selected, updates))
            selected.reset();
        if (!selected) m_extraMasks.clear();
        if (selected) {
            std::erase_if(extraSelections, [&](const auto &entry) { return !upload(entry.first, updates); });
        }
        if (!resolveUploads(cb, updates)) return;
        updates->updateDynamicBuffer(m_instances.get(), 0, instanceBytes, offsets.data());
        if (m_metrics) {
            m_metrics->uploadPending = m_scene != m_requestedScene;
            m_metrics->uploadFailed = false;
        }
        if (selected) {
            m_extraMasks.resize(extraSelections.size());
            for (size_t i = 0; i < extraSelections.size(); ++i) {
                const auto &[mesh, transform] = extraSelections[i];
                auto &mask = m_extraMasks[i];
                if (!mask.uniform) {
                    mask.uniform.reset(rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 64));
                    if (!mask.uniform->create())
                        qFatal("Selection uniforms");
                    mask.bindings = bindings(mask.uniform.get(), m_atlas.get(), m_atlasSampler.get(), false);
                }
                auto matrix = rhi()->clipSpaceCorrMatrix() * m_matrix * transform;
                updates->updateDynamicBuffer(mask.uniform.get(), 0, 64, matrix.constData());
            }
            if (!m_selectionMask.target ||
                m_selectionMask.color->pixelSize() != renderTarget()->pixelSize()) {
                m_outlinePipe.reset();
                m_outlineBindings.reset();
                m_maskPipe.reset();
                m_occlusionPipe.reset();
                m_selectionMask.create(rhi(), renderTarget()->pixelSize(), QRhiTexture::RGBA8);
                m_outlineBindings =
                    bindings(m_uniform.get(), m_selectionMask.color.get(), m_nearest.get(), false);
            }
            if (!m_maskPipe)
                m_maskPipe = pipeline(":/shaders/shadow.vert.qsb", ":/shaders/selection.frag.qsb",
                                      m_maskBindings.get(), m_selectionMask.target.get());
            if (m_builderActive && !m_occlusionPipe)
                m_occlusionPipe = pipeline(":/shaders/shadow.vert.qsb", ":/shaders/occlusion.frag.qsb",
                                           m_occlusionBindings.get(), m_selectionMask.target.get());
            if (!m_outlinePipe)
                m_outlinePipe = pipeline(":/shaders/outline.vert.qsb",
                                         m_builderActive ? ":/shaders/building-outline.frag.qsb"
                                                         : ":/shaders/outline.frag.qsb",
                                         m_outlineBindings.get(), renderTarget(), false, true);
            const auto mvp = rhi()->clipSpaceCorrMatrix() * m_matrix * selectedTransform;
            updates->updateDynamicBuffer(m_maskUniform.get(), 0, 64, mvp.constData());
            if (m_builderActive) {
                const auto occlusionMvp = rhi()->clipSpaceCorrMatrix() * m_matrix;
                updates->updateDynamicBuffer(m_occlusionUniform.get(), 0, 64, occlusionMvp.constData());
            }
        }
        evictMeshes([&](const auto &entry) {
            return entry.second.retainedFrame != m_residencyFrame &&
                   entry.second.cachedFrame != m_residencyFrame &&
                   !m_sceneMeshes.contains(entry.first) && !m_stagePins.contains(entry.first);
        });
        rebuildPipelines();
        if (m_lights.count) m_lights.project(m_matrix,m_environment.haze/100.f);
        auto main = sceneUniform(m_matrix, m_camera, false, shadows, shadowViews);
        if (!reflection)
            main[126] = 0;
        updates->updateDynamicBuffer(m_uniform.get(), 0, UniformFloats * 4, main.data());
        if (updateReflection || (reflection && m_qtMirrorStale)) {
            const auto reflectedUniform =
                sceneUniform(reflectedView, reflectedCamera, true, shadows, shadowViews);
            updates->updateDynamicBuffer(m_reflectionUniform.get(), 0, UniformFloats * 4,
                                         reflectedUniform.data());
        }
        for (const auto &[mesh, transform] : m_objectTransforms) {
            auto it = m_chunks.find(mesh);
            if (it == m_chunks.end())
                continue;
            auto &c = it->second;
            auto buffer = [&](int size) {
                auto b = std::unique_ptr<QRhiBuffer>(
                    rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, size));
                if (!b->create())
                    qFatal("Object uniforms");
                return b;
            };
            if (!c.objectUniform) {
                c.objectUniform = buffer(UniformFloats * 4);
                c.objectReflectionUniform = buffer(UniformFloats * 4);
                c.objectBindings = bindings(c.objectUniform.get(), m_atlas.get(), m_atlasSampler.get());
                c.objectReflectionBindings =
                    bindings(c.objectReflectionUniform.get(), m_atlas.get(), m_atlasSampler.get());
                for (int i = 0; i < 2; ++i) {
                    c.objectShadowUniform[i] = buffer(64);
                    c.objectShadowBindings[i] =
                        bindings(c.objectShadowUniform[i].get(), m_atlas.get(), m_atlasSampler.get(), false);
                }
            }
            auto objectUniform = main;
            if (c.waterCount && !c.objectWaterBindings)
                c.objectWaterBindings = waterBindings(c.objectUniform.get());
            // Regions describe columns (including visible structures and
            // foliage). Brushes still affect only the terrain under them.
            if (objectUniform[24]>0) objectUniform[24]=0;
            objectUniform[165] = 1;
            std::memcpy(objectUniform.data() + 168, transform.constData(), 64);
            updates->updateDynamicBuffer(c.objectUniform.get(), 0, UniformFloats * 4, objectUniform.data());
            if (updateReflection || (reflection && m_qtMirrorStale)) {
                auto reflectedUniform =
                    sceneUniform(reflectedView, reflectedCamera, true, shadows, shadowViews);
                reflectedUniform[165] = 1;
                std::memcpy(reflectedUniform.data() + 168, transform.constData(), 64);
                updates->updateDynamicBuffer(c.objectReflectionUniform.get(), 0, UniformFloats * 4,
                                             reflectedUniform.data());
            }
            for (int i = 0; i < 2; ++i) {
                if (!m_qtShadowStale[i] && !updateCascades[i])
                    continue;
                auto matrix = rhi()->clipSpaceCorrMatrix() * m_shadowView[i] * transform;
                updates->updateDynamicBuffer(c.objectShadowUniform[i].get(), 0, 64, matrix.constData());
            }
        }
        m_copyDraws.resize(copies.size());
        for (size_t i = 0; i < copies.size(); ++i) {
            auto &draw = m_copyDraws[i];
            if (!draw.uniform) {
                draw.uniform.reset(rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, UniformFloats * 4));
                if (!draw.uniform->create()) qFatal("Copy uniforms");
                draw.bindings = bindings(draw.uniform.get(), m_atlas.get(), m_atlasSampler.get());
            }
            if (!draw.water && m_chunks.at(copies[i].first).waterCount)
                draw.water = waterBindings(draw.uniform.get());
            auto data = main;
            if (data[24]>0) data[24]=0;
            data[165] = 1;
            std::memcpy(data.data() + 168, copies[i].second.constData(), 64);
            updates->updateDynamicBuffer(draw.uniform.get(), 0, UniformFloats * 4, data.data());
        }
        if (m_boundsDirty && !m_boundsVertices.empty()) {
            const int bytes = int(m_boundsVertices.size() * sizeof(wb::Vertex));
            if (!m_boundsBuffer || m_boundsBuffer->size() < bytes) {
                m_boundsBuffer.reset(rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, bytes));
                if (!m_boundsBuffer->create())
                    qFatal("Unable to create PCG bounds buffer");
            }
            updates->updateDynamicBuffer(m_boundsBuffer.get(), 0, bytes, m_boundsVertices.data());
            m_boundsDirty = false;
        }
        bool presentShared = false;
#ifdef Q_OS_WIN
        for (int i=0;i<2;++i)
            if (updateCascades[i]) ++m_effectVersions[i];
        if (updateReflection) ++m_effectVersions[2];
        if (sharedEffects) {
            using Bridge = wb::Dx12Interop;
            const auto total = visible.size() + copies.size() + reflected.size() + casters[0].size() + casters[1].size() + rayObjects.size();
            std::vector<Bridge::Draw> draws;
            std::vector<wb::MeshPtr> submitted;
            draws.reserve(std::min(total + m_upcoming.size(), Bridge::MaxMeshes));
            submitted.reserve(std::min(total + m_upcoming.size(), Bridge::MaxMeshes + 1));
            auto append = [&](const auto &list, const auto &runs, uint8_t mask) {
                for (const auto &mesh : list) {
                    if (draws.size() == Bridge::MaxMeshes) break;
                    submitted.push_back(mesh);
                    auto &item = draws.emplace_back();
                    item.passes = mask;
                    const auto transform = m_objectTransforms.find(mesh);
                    if (transform != m_objectTransforms.end()) item.transform = transform->second;
                    item.water = m_environment.water &&
                        (!m_seaPreview || mesh == m_seaPreview || transform != m_objectTransforms.end());
                    if (const auto it = runs.find(mesh); it != runs.end())
                        item.offsets = std::span(offsets).subspan(it->second.offset / 12, it->second.count);
                }
            };
            append(visible, mainRuns, Bridge::MainPass);
            for (const auto &[mesh, transform] : copies) {
                if (draws.size() == Bridge::MaxMeshes) break;
                submitted.push_back(mesh);
                draws.push_back({transform, {}, m_environment.water, Bridge::MainPass});
            }
            append(reflected, mirrorRuns, Bridge::ReflectionPass);
            append(casters[0], shadowRuns[0], Bridge::NearShadowPass);
            append(casters[1], shadowRuns[1], Bridge::FarShadowPass);
            append(rayObjects, rayRuns, Bridge::RayPass);
            // Keep displaying the last complete geometry at the *current*
            // camera while Qt stages a moving high-detail cutout. Queue the
            // same incoming buffers on the producer before the atomic switch.
            if (m_stagingScene && m_enablePresentation && total <= Bridge::MaxMeshes)
                for (const auto &mesh : m_upcoming) {
                    if (submitted.size() >= Bridge::MaxMeshes) break;
                    submitted.push_back(mesh);
                    const bool water = m_environment.water && !m_seaPreview && !mesh->water.empty() &&
                                       isVisible(mesh, m_matrix);
                    draws.push_back({{}, {}, water, Bridge::Preload});
                }
            // The bridge must never report an over-budget partial frame as complete.
            if (total > Bridge::MaxMeshes) submitted.emplace_back();
            const bool eligible = m_enablePresentation && total <= Bridge::MaxMeshes &&
                (!m_metrics || !m_metrics->uploadFailed.load());
            main[143] = m_navigatingRays ? 1.f : 0.f;
            auto view = main;
            view[124] = view[135] = 0; // Clouds and waves animate without changing scene content.
            if (!main[24]) std::fill(view.begin()+20, view.begin()+24, 0.f);
            if (!m_sharedToken || m_sharedScene.lock() != m_scene || movedObjects || updateShadow || m_boundsRevision != m_sharedBoundsRevision ||
                m_sharedView != view || m_sharedGI != (post[3] != 0) || m_wasEligible != eligible) {
                ++m_sharedToken;
                m_sharedView = view;
                m_sharedBoundsRevision = m_boundsRevision;
                m_sharedGI = post[3] != 0;
                m_sharedScene = m_scene;
                m_wasEligible = eligible;
                m_pendingFrames = 0;
            }
            m_interop.setAntialias(m_mainSamples > 1);
            m_interop.setEffects(m_effectVersions[0],m_effectVersions[1],m_effectVersions[2]);
            m_interop.probe(rhi(), submitted, m_matrix, draws, assets ? &assets->atlas : nullptr,
                            main, m_uploadedSeaMask, main[140] ? &m_interopSky : nullptr, m_sharedToken,
                            m_post ? std::span<const float>(post) : std::span<const float>{},
                            std::span<const wb::Vertex>(m_boundsVertices).first(m_lineCount),
                            std::span<const wb::Vertex>(m_boundsVertices).subspan(m_lineCount), &m_tintImage);
            auto *image = m_interop.output();
            if (eligible && image && m_interop.outputComplete() && m_interop.outputToken() == m_sharedToken) {
                if (!m_presentSize) {
                    m_presentSize.reset(rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 16));
                    if (!m_presentSize->create()) m_presentSize.reset();
                }
                if (m_presentSize && (!m_presentBindings || m_presentSource != image)) {
                    m_presentPipeline.reset();
                    m_presentSource = image;
                    m_presentBindings.reset(rhi()->newShaderResourceBindings());
                    using Binding = QRhiShaderResourceBinding;
                    m_presentBindings->setBindings({
                        Binding::uniformBuffer(0, Binding::FragmentStage, m_presentSize.get()),
                        Binding::sampledTexture(1, Binding::FragmentStage, image, m_linear.get())});
                    if (!m_presentBindings->create()) m_presentBindings.reset();
                }
                if (m_presentBindings && !m_presentPipeline)
                    m_presentPipeline = pipeline(":/shaders/outline.vert.qsb", ":/shaders/interop.frag.qsb",
                                                 m_presentBindings.get(), renderTarget(), false, true, false, true);
                if (m_presentPipeline) {
                    const auto size = renderTarget()->pixelSize();
                    float scale[4] = {1.f/size.width(), 1.f/size.height(), 0, 0};
                    updates->updateDynamicBuffer(m_presentSize.get(), 0, sizeof(scale), scale);
                    presentShared = true;
                    if (m_interop.stats().rayPending && m_pendingFrames++ < 1024) update();
                }
            } else if (eligible && m_interop.available() && !m_interop.stats().frameDropped && m_pendingFrames++ < 1024) {
                update(); // Bounded drain for static scenes without animated water.
            }
        }
        if (requestedInterop && !m_interop.requested()) {
            // A failed producer falls back permanently until the next mode
            // switch. Release the SRBs before destroying their shared image.
            m_presentPipeline.reset();
            m_presentBindings.reset();
            m_presentSource = nullptr;
            m_interop.configure(false, false, false, false);
            m_interopSky = {};
        }
        if (m_metrics) {
            const auto s = m_interop.available() ? m_interop.stats() : wb::Dx12Interop::Stats{};
            m_metrics->rayWaitMicros = s.waitMicros;
            m_metrics->sharedCopies = s.copies;
            m_metrics->sharedUploads = s.uploads;
            m_metrics->sharedReuses = s.reuses;
            m_metrics->sharedBusy = s.busy;
            m_metrics->sharedSkipped = s.dropped;
            m_metrics->sharedComplete = s.completeCopies;
            m_metrics->sharedPending = s.pending;
            m_metrics->sharedFrameDropped = s.frameDropped;
            const auto limit = sharedEffects ? s.limit : wb::Dx12Interop::Limit::None;
            m_metrics->sharedLimit = int(limit);
            m_metrics->sharedGeometryBudgetBytes = s.geometryBudget;
            m_metrics->sharedTextureBudgetBytes = s.textureBudget;
            m_metrics->localBudgetBytes = s.localBudget;
            m_metrics->localUsageBytes = s.localUsage;
            m_metrics->sharedEffectMeshes = s.effectMeshes;
            m_metrics->sharedDrawnEffects = s.drawnEffectMeshes;
            m_metrics->sharedVisible = s.visibleMeshes;
            m_metrics->sharedDrawn = s.drawnMeshes;
            m_metrics->sharedDrawCalls = s.drawCalls;
            m_metrics->sharedTextureBytes = s.textureBytes;
            m_metrics->sharedResidentBytes = s.residentBytes + s.spareBytes;
            m_metrics->sharedSpareBytes = s.spareBytes;
            m_metrics->sharedRecycled = s.recycled;
            m_metrics->sharedUploadBytes = s.frameUploadBytes;
            m_metrics->sharedAlpha = s.transparentDraws;
            m_metrics->sharedWater = s.waterDraws;
            m_metrics->sharedSky = s.skyDraws;
            m_metrics->sharedShadow = s.shadowDraws;
            m_metrics->sharedReflections = s.reflectionDraws;
            m_metrics->sharedInstances = s.instanceDraws;
            m_metrics->sharedWicked = s.wicked;
            m_metrics->sharedRayCapable = s.raytracing;
            m_metrics->sharedToken = m_sharedToken;
            m_metrics->sharedOutputToken = m_interop.outputToken();
            m_metrics->rayFrames = s.rayFrames;
            m_metrics->rayDraws = s.rayDraws;
            m_metrics->rayInstances = s.rayInstances;
            m_metrics->rayTriangles = s.rayTriangles;
            m_metrics->rayBytes = s.rayBytes;
            m_metrics->rayPending = s.rayPending;
            m_metrics->raySkipped = s.raySkipped;
            m_metrics->rayBuilt = s.rayBuilt;
            m_metrics->rayReused = s.rayReused;
            m_metrics->rendererStatus = !m_rendererMode ? 0 :
                !m_interop.requested() || rhi()->backend() != QRhi::D3D11 ? 4 :
                !s.frames ? 1 :
                !presentShared && limit == wb::Dx12Interop::Limit::Geometry ? 9 :
                !presentShared && limit == wb::Dx12Interop::Limit::Texture ? 10 :
                !presentShared && limit == wb::Dx12Interop::Limit::Draw ? 11 :
                !presentShared ? 6 : m_rendererMode == 1 ? 2 :
                s.dxrPresented ? 3 : s.rayPending ? 1 : !s.dxrReady || s.raySkipped ? 5 :
                s.rayInstances ? 8 : 7;
            if (!m_interop.available()) m_metrics->sharedToken = m_metrics->sharedOutputToken = 0;
        }
#endif
        if (m_metrics) m_metrics->sharedActive = presentShared;
        cb->resourceUpdate(updates);
        // Produce each expensive pass once. On the first fallback frame refresh
        // Qt's independent targets even when the light/camera is stationary.
        if (presentShared) {
            for (int i = 0; i < 2; ++i) m_qtShadowStale[i] |= updateCascades[i];
            m_qtMirrorStale |= updateReflection;
        }
        if (updateShadow || (!presentShared && shadows && staleShadow)) {
            for (int i = 0; i < 2; ++i) {
                if (presentShared || (!updateCascades[i] && !m_qtShadowStale[i]))
                    continue;
                cb->beginPass(m_shadows[i].target.get(), Qt::white, {1, 0});
                viewport(cb, m_shadows[i].target.get());
                cb->setGraphicsPipeline(m_shadow.get());
                for (const auto &src : casters[i]) {
                    auto &c = m_chunks.at(src);
                    cb->setShaderResources(c.objectUniform ? c.objectShadowBindings[i].get()
                                           : c.colors      ? m_shadowSurfaceBindings[i].get()
                                                           : m_shadowBindings[i].get());
                    draw(cb, c.opaque.get(), c.opaqueCount, c.indices.get(), c.indexCount,
                         runFor(shadowRuns[i], src));
                }
                cb->endPass();
            }
            if (!presentShared) m_qtShadowStale = {};
            if (updateCascades[1]) m_deferredFarShadow = false;
            else if (movedObjects || m_shadowScene != m_scene) m_deferredFarShadow = true;
            m_shadowReady = true;
            m_shadowScene = m_scene;
            m_shadowSun = m_environment.sunDirection();
        }
        auto opaquePass = [&](const std::vector<wb::MeshPtr> &meshes, bool reflectedPass) {
            cb->setGraphicsPipeline(reflectedPass ? m_reflectOpaque.get() : m_opaque.get());
            for (const auto &src : meshes) {
                auto &c = m_chunks.at(src);
                cb->setShaderResources(
                    c.objectUniform
                        ? (reflectedPass ? c.objectReflectionBindings.get() : c.objectBindings.get())
                    : reflectedPass ? (c.colors ? c.reflectionBindings.get() : m_reflectionBindings.get())
                                    : (c.colors ? c.mainBindings.get() : m_mainBindings.get()));
                draw(cb, c.opaque.get(), c.opaqueCount, c.indices.get(), c.indexCount,
                     runFor(reflectedPass ? mirrorRuns : mainRuns, src));
            }
        };
        if (!presentShared && reflection && (updateReflection || m_qtMirrorStale)) {
            m_qtMirrorStale = false;
            cb->beginPass(m_reflection.target.get(), QColor("#202c3b"), {1, 0});
            viewport(cb, m_reflection.target.get());
            if (m_environment.enabled) {
                cb->setGraphicsPipeline(m_reflectSky.get());
                cb->setShaderResources(m_reflectionSkyBindings.get());
                cb->draw(3);
                ++m_draws;
            }
            opaquePass(reflected, true);
            // A mirror is a second camera. The glass over the mirrored scene
            // uses its own view direction and the opaque pass's depth buffer.
            std::erase_if(reflected, [](const auto &mesh) { return mesh->transparent.empty(); });
            const auto depth = [&](const auto &mesh) {
                const auto it = m_objectTransforms.find(mesh);
                auto p = it == m_objectTransforms.end() ? mesh->center : it->second.map(mesh->center);
                return (p - reflectedCamera).lengthSquared();
            };
            std::stable_sort(reflected.begin(), reflected.end(),
                             [&](const auto &a, const auto &b) { return depth(a) > depth(b); });
            if (!reflected.empty()) {
                cb->setGraphicsPipeline(m_reflectAlpha.get());
                for (const auto &src : reflected) {
                    const auto &c = m_chunks.at(src);
                    cb->setShaderResources(c.objectUniform ? c.objectReflectionBindings.get()
                                                           : m_reflectionBindings.get());
                    draw(cb, c.transparent.get(), c.transparentCount, nullptr, 0, runFor(mirrorRuns,src));
                }
            }
            cb->endPass();
            auto *mips = rhi()->nextResourceUpdateBatch();
            mips->generateMips(m_reflection.color.get());
            cb->resourceUpdate(mips);
        }
        if (updateReflection) {
            m_reflectedScene = m_scene;
            m_reflectedEnvironment = m_environment;
        }
        if (selected) {
            cb->beginPass(m_selectionMask.target.get(), Qt::black, {1, 0});
            viewport(cb, m_selectionMask.target.get());
            if (m_builderActive) {
                cb->setGraphicsPipeline(m_occlusionPipe.get());
                cb->setShaderResources(m_occlusionBindings.get());
                for (const auto &mesh : visible) {
                    const auto &occluder = m_chunks.at(mesh);
                    draw(cb, occluder.opaque.get(), occluder.opaqueCount, occluder.indices.get(),
                         occluder.indexCount, runFor(mainRuns, mesh));
                }
            }
            cb->setGraphicsPipeline(m_maskPipe.get());
            auto drawMask = [&](const auto &mesh, auto *resources) {
                cb->setShaderResources(resources);
                const auto &c = m_chunks.at(mesh);
                draw(cb, c.opaque.get(), c.opaqueCount, c.indices.get(), c.indexCount);
                draw(cb, c.transparent.get(), c.transparentCount);
                draw(cb, c.water.get(), c.waterCount);
            };
            drawMask(selected, m_maskBindings.get());
            for (size_t i = 0; i < extraSelections.size(); ++i)
                drawMask(extraSelections[i].first, m_extraMasks[i].bindings.get());
            cb->endPass();
        }
#ifdef Q_OS_WIN
        if (presentShared) {
            cb->beginPass(renderTarget(), Qt::black, {1, 0});
            viewport(cb, renderTarget());
            cb->setGraphicsPipeline(m_presentPipeline.get());
            cb->setShaderResources(m_presentBindings.get());
            cb->draw(3);
            ++m_draws;
            if (m_metrics) {
                ++m_metrics->sharedPresented;
                if (m_post && post[3] > .5f) ++m_metrics->giFrames;
                if (m_post && m_shutter > 0) ++m_metrics->blurFrames;
            }
        } else
#endif
        {
            cb->beginPass(sceneTarget(), m_post ? QColor(32,44,59,0) : QColor("#202c3b"), {1, 0});
            viewport(cb, sceneTarget());
            if (m_environment.enabled) {
                cb->setGraphicsPipeline(m_sky.get());
                cb->setShaderResources(m_skyBindings.get());
                cb->draw(3);
                ++m_draws;
            }
            opaquePass(visible, false);
            for (size_t i = 0; i < copies.size(); ++i) {
                const auto &c = m_chunks.at(copies[i].first);
                cb->setShaderResources(m_copyDraws[i].bindings.get());
                draw(cb, c.opaque.get(), c.opaqueCount, c.indices.get(), c.indexCount);
            }
            if (!m_boundsVertices.empty()) {
                cb->setGraphicsPipeline(m_boundsPipe.get());
                cb->setShaderResources(m_boundsBindings.get());
                draw(cb, m_boundsBuffer.get(), m_lineCount);
                if (m_fillPipe && int(m_boundsVertices.size())>m_lineCount) {
                    cb->setGraphicsPipeline(m_fillPipe.get());
                    cb->setShaderResources(m_boundsBindings.get());
                    cb->draw(int(m_boundsVertices.size())-m_lineCount,1,m_lineCount);
                    ++m_draws;
                }
            }
            std::erase_if(visible, [](const wb::MeshPtr &mesh) {
                return mesh->transparent.empty() && mesh->water.empty();
            });
            auto displayedCenter = [&](const wb::MeshPtr &mesh) {
                const auto found = m_objectTransforms.find(mesh);
                return found == m_objectTransforms.end() ? mesh->center : found->second.map(mesh->center);
            };
            std::sort(visible.begin(), visible.end(), [&](const auto &a, const auto &b) {
                return (displayedCenter(a) - m_camera).lengthSquared() >
                       (displayedCenter(b) - m_camera).lengthSquared();
            });
            if (m_environment.water) {
                cb->setGraphicsPipeline(m_water.get());
                cb->setShaderResources(m_waterBindings.get());
                for (const auto &src : visible) {
                    // Terrain water is replaced during the height gesture; explicit object water stays.
                    if (m_seaPreview && src != m_seaPreview && !m_objectTransforms.contains(src))
                        continue;
                    auto &c = m_chunks.at(src);
                    cb->setShaderResources(c.objectWaterBindings ? c.objectWaterBindings.get()
                                                                 : m_waterBindings.get());
                    draw(cb, c.water.get(), c.waterCount);
                }
                for (size_t i = 0; i < copies.size(); ++i) {
                    if (!m_copyDraws[i].water) continue;
                    const auto &c = m_chunks.at(copies[i].first);
                    cb->setShaderResources(m_copyDraws[i].water.get());
                    draw(cb, c.water.get(), c.waterCount);
                }
            }
            cb->setGraphicsPipeline(m_alpha.get());
            cb->setShaderResources(m_mainBindings.get());
            for (const auto &src : visible) {
                auto &c = m_chunks.at(src);
                cb->setShaderResources(c.objectUniform ? c.objectBindings.get() : m_mainBindings.get());
                draw(cb, c.transparent.get(), c.transparentCount);
            }
            for (size_t i = 0; i < copies.size(); ++i) {
                const auto &c = m_chunks.at(copies[i].first);
                cb->setShaderResources(m_copyDraws[i].bindings.get());
                draw(cb, c.transparent.get(), c.transparentCount);
            }
            if (m_post) {
                cb->endPass();
                cb->beginPass(renderTarget(),Qt::black,{1,0});
                viewport(cb,renderTarget());
                cb->setGraphicsPipeline(m_post->resolve.get());
                cb->setShaderResources(m_post->bindings.get());
                cb->draw(3);
                ++m_draws;
                if (m_metrics) {
                    if (m_screenGI && m_environment.enabled) ++m_metrics->giFrames;
                    if (m_shutter>0) ++m_metrics->blurFrames;
                }
            }
        }
        if (selected) {
            cb->setGraphicsPipeline(m_outlinePipe.get());
            cb->setShaderResources(m_outlineBindings.get());
            cb->draw(3);
            ++m_draws;
        }
        cb->endPass();
        if (m_frames)
            ++(*m_frames);
        if (m_metrics) {
            m_metrics->seaPreview = bool(m_seaPreview);
            m_metrics->seaSurface = seaSurface();
            m_metrics->renderedMeshRevision = m_scene ? m_scene->revision : 0;
            m_metrics->renderedSourceRevision = m_scene ? m_scene->sourceRevision : 0;
            m_metrics->previewSourceRevision = std::max(m_metrics->renderedSourceRevision.load(),m_previewSource);
            const auto size = m_reflection.color->pixelSize();
            int mipPixels = 0;
            for (QSize mip = size;;
                 mip = QSize(std::max(1, mip.width() / 2), std::max(1, mip.height() / 2))) {
                mipPixels += mip.width() * mip.height();
                if (mip == QSize(1, 1))
                    break;
            }
            const int effectBytes =
                (m_post ? m_post->size.width()*m_post->size.height()*
                    (8+(m_post->samples>1 ? 8*m_post->samples : 0)+4*m_post->samples) : 0) +
                (m_shadowSizes[0] * m_shadowSizes[0] + m_shadowSizes[1] * m_shadowSizes[1]) * 8 +
                size.width() * size.height() * 4 + mipPixels * 4;
            m_metrics->gpuMicros = int(cb->lastCompletedGpuTime() * 1e6);
            m_metrics->pixelWidth = renderTarget()->pixelSize().width();
            m_metrics->pixelHeight = renderTarget()->pixelSize().height();
            m_metrics->objectBatches = batches;
            m_metrics->objectTriangles = objectTriangles;
            m_metrics->objectLods = objectLods;
            m_metrics->submitMicros = int(timer.nsecsElapsed() / 1000);
            m_metrics->uploadKiB = int(m_uploadBytes / 1024);
            m_metrics->residentKiB = int(m_residentBytes / 1024);
            m_metrics->draws = m_draws;
            m_metrics->effectKiB = effectBytes / 1024;
            m_metrics->visibleWater = visibleWater;
            if (updateShadow)
                ++m_metrics->shadowUpdates;
            if (updateCascades[1])
                ++m_metrics->farShadowUpdates;
            if (updateReflection)
                ++m_metrics->reflectionUpdates;
        }
    }
};
} // namespace
QQuickRhiItemRenderer *createTerrainRenderer() {
    return new Renderer;
}
