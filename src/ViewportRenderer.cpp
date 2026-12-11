#include "ViewportRenderer.h"
#include "Viewport.h"
#include "core/RenderSupport.h"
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
#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>

namespace {
constexpr int UniformFloats = 200;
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
struct GpuChunk {
    std::unique_ptr<QRhiBuffer> opaque, transparent, water, indices;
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
    int m_textureAnisotropy = 8;
    bool m_blockGrid = false;
    QRhi *m_rhi = nullptr;
    std::unique_ptr<QRhiBuffer> m_uniform, m_reflectionUniform;
    std::array<std::unique_ptr<QRhiBuffer>, 2> m_shadowUniform;
    std::unique_ptr<QRhiTexture> m_atlas, m_white, m_skyTexture;
    std::unique_ptr<QRhiSampler> m_atlasSampler, m_nearest, m_surfaceSampler, m_linear, m_skySampler;
    std::unique_ptr<QRhiShaderResourceBindings> m_mainBindings, m_reflectionBindings, m_skyBindings,
        m_reflectionSkyBindings, m_waterBindings, m_boundsBindings;
    std::array<std::unique_ptr<QRhiShaderResourceBindings>, 2> m_shadowBindings, m_shadowSurfaceBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_opaque, m_alpha, m_water, m_sky, m_reflectOpaque, m_reflectSky,
        m_shadow, m_boundsPipe;
    std::unique_ptr<QRhiBuffer> m_boundsBuffer;
    std::vector<wb::Vertex> m_boundsVertices;
    bool m_boundsDirty = true;
    std::array<Target, 2> m_shadows;
    Target m_reflection, m_selectionMask;
    std::unique_ptr<QRhiBuffer> m_maskUniform, m_occlusionUniform;
    std::unique_ptr<QRhiShaderResourceBindings> m_maskBindings, m_outlineBindings, m_occlusionBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_maskPipe, m_outlinePipe, m_occlusionPipe;
    wb::MeshPtr m_builderSelection;
    QMatrix4x4 m_builderSelectionMatrix;
    bool m_builderActive = false;
    QString m_selectedId;
    wb::MeshPtr m_proxy, m_seaPreview;
    float m_desiredSea = 0;
    bool m_seaEditing = false;
    float seaSurface() const { return m_seaPreview ? m_desiredSea : m_scene ? m_scene->seaSurface : 0; }
    std::map<wb::MeshPtr, GpuChunk, std::owner_less<wb::MeshPtr>> m_chunks;
    std::shared_ptr<const wb::AssetLibrary> m_uploadedAssets;
    bool m_textureReady = false, m_whiteReady = false, m_skyTextureReady = false, m_skyTextureValid = false;
    QString m_skyTexturePath, m_uploadedSkyTexturePath;
    wb::Environment m_environment, m_reflectedEnvironment;
    std::shared_ptr<RenderMetrics> m_metrics;
    std::shared_ptr<const wb::MeshScene> m_scene, m_shadowScene, m_reflectedScene;
    std::shared_ptr<const wb::MeshScene> m_requestedScene, m_stagingScene, m_failedScene;
    std::vector<wb::MeshPtr> m_stageMeshes;
    size_t m_stageCursor = 0;
    std::set<wb::MeshPtr, std::owner_less<wb::MeshPtr>> m_uploadedThisFrame;
    unsigned m_uploadRetry = 0;
    std::shared_ptr<std::atomic_int> m_frames;
    QMatrix4x4 m_matrix, m_reflectedView, m_reflectionSample;
    std::array<QMatrix4x4, 2> m_shadowView, m_shadowSample;
    QVector3D m_camera, m_shadowSun;
    wb::Hit m_hit;
    QRect m_selection;
    int m_radius = 4, m_tool = 0, m_brushShape = 0;
    QMatrix4x4 m_brushInverse;
    double m_decay = 0;
    QElapsedTimer m_clock;
    bool m_shadowReady = false, m_reflectionReady = false;
    size_t m_uploadBytes = 0;
    int m_draws = 0, m_shadowQuality = 2;
    std::array<int, 2> m_shadowSizes{4096, 2048};
    wb::CreationState m_creation;
    wb::MeshPtr m_buildingMesh;
    QMatrix4x4 m_buildingMatrix;
    wb::MeshPtr m_ghost;
    QMatrix4x4 m_ghostMatrix;
    std::map<wb::MeshPtr, QMatrix4x4, std::owner_less<wb::MeshPtr>> m_objectTransforms,
        m_lastObjectTransforms;
    QMatrix4x4 objectTransform(const wb::MeshScene::Object &object) const {
        for (const auto &p : m_creation.presets)
            if (p.id == object.ownerId) {
                if (p.position == object.placement.position && p.scale == object.placement.scale &&
                    p.rotation == object.placement.rotation)
                    return {};
                return placementMatrix(p) * placementMatrix(object.placement).inverted();
            }
        // PCG bounds preview independently. Keep published scatter meshes in place
        // until generation publishes their new placements, including while busy.
        return {};
    }
    void bindWater() {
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
                                                       m_reflection.color.get(), m_surfaceSampler.get())});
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
        m_boundsPipe.reset();
        m_water.reset();
        m_reflectOpaque.reset();
        m_reflectSky.reset();
        m_maskPipe.reset();
        m_occlusionPipe.reset();
        m_outlinePipe.reset();
        m_maskBindings = bindings(m_maskUniform.get(), m_atlas.get(), m_atlasSampler.get(), false);
        m_occlusionBindings = bindings(m_occlusionUniform.get(), m_atlas.get(), m_atlasSampler.get(), false);
        m_mainBindings = bindings(m_uniform.get(), m_atlas.get(), m_atlasSampler.get());
        m_reflectionBindings = bindings(m_reflectionUniform.get(), m_atlas.get(), m_atlasSampler.get());
        for (int i = 0; i < 2; ++i)
            m_shadowBindings[i] =
                bindings(m_shadowUniform[i].get(), m_atlas.get(), m_atlasSampler.get(), false);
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
        if (!m_reflectSky)
            m_reflectSky = pipeline(":/shaders/sky.vert.qsb", ":/shaders/sky.frag.qsb",
                                    m_reflectionSkyBindings.get(), m_reflection.target.get(), false, true);
        if (!m_opaque)
            m_opaque = pipeline(":/shaders/voxel.vert.qsb", ":/shaders/voxel.frag.qsb", m_mainBindings.get(),
                                renderTarget());
        if (!m_boundsPipe)
            m_boundsPipe = pipeline(":/shaders/bounds.vert.qsb", ":/shaders/bounds.frag.qsb",
                                    m_boundsBindings.get(), renderTarget(), true, false, true);
        if (!m_alpha)
            m_alpha = pipeline(":/shaders/voxel.vert.qsb", ":/shaders/voxel.frag.qsb", m_mainBindings.get(),
                               renderTarget(), true);
        if (!m_sky)
            m_sky = pipeline(":/shaders/sky.vert.qsb", ":/shaders/sky.frag.qsb", m_skyBindings.get(),
                             renderTarget(), false, true);
        if (!m_water)
            m_water = pipeline(":/shaders/voxel.vert.qsb", ":/shaders/water.frag.qsb", m_waterBindings.get(),
                               renderTarget(), true);
    }
    std::unique_ptr<QRhiGraphicsPipeline> pipeline(const char *vert, const char *frag,
                                                   QRhiShaderResourceBindings *srb, QRhiRenderTarget *rt,
                                                   bool alpha = false, bool sky = false, bool lines = false) {
        auto p = std::unique_ptr<QRhiGraphicsPipeline>(rhi()->newGraphicsPipeline());
        p->setShaderStages(
            {{QRhiShaderStage::Vertex, shader(vert)}, {QRhiShaderStage::Fragment, shader(frag)}});
        if (!sky) {
            QRhiVertexInputLayout layout;
            layout.setBindings({QRhiVertexInputBinding(sizeof(wb::Vertex))});
            layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                                  {0, 1, QRhiVertexInputAttribute::Float3, 12},
                                  {0, 2, QRhiVertexInputAttribute::Float4, 24},
                                  {0, 3, QRhiVertexInputAttribute::Float2, 40}});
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
        if (rt == renderTarget())
            blend.colorWrite = QRhiGraphicsPipeline::R | QRhiGraphicsPipeline::G | QRhiGraphicsPipeline::B;
        if (alpha) {
            blend.enable = true;
            blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
            blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        }
        p->setTargetBlends({blend});
        p->setSampleCount(rt->sampleCount());
        p->setShaderResourceBindings(srb);
        p->setRenderPassDescriptor(rt->renderPassDescriptor());
        if (!p->create())
            qFatal("Unable to create terrain/effect graphics pipeline");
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
            if (!m_atlas->create() || !m_white->create() || !m_skyTexture->create())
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
        m_outlinePipe.reset(); // Main target sample count may have changed.
        m_opaque.reset();
        m_boundsPipe.reset();
        m_alpha.reset();
        m_sky.reset();
        m_water.reset();
        const QSize viewSize = renderTarget()->pixelSize();
        const float scale = std::min(.5f, 1024.f / std::max(viewSize.width(), viewSize.height()));
        const QSize reflectSize(std::max(64, int(viewSize.width() * scale)),
                                std::max(64, int(viewSize.height() * scale)));
        if (!m_reflection.target || m_reflection.color->pixelSize() != reflectSize) {
            m_reflectOpaque.reset();
            m_reflectSky.reset();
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
        for (const auto &v : m_creation.volumes)
            if (v.visible) {
                box(v.min, v.max, v.id == m_selectedId, v.id == m_selectedId ? 1.f : .85f, v.orientation());
                const float inset = std::min(
                    {v.transition, (v.max.x() - v.min.x()) * .475f, (v.max.z() - v.min.z()) * .475f});
                if (inset > 0)
                    box(v.min + QVector3D(inset, 0, inset), v.max - QVector3D(inset, 0, inset),
                        v.id == m_selectedId, .45f, v.orientation());
            }
        if (viewport.hasGhostBounds())
            box(viewport.ghostMin(), viewport.ghostMax(), true, .85f, viewport.ghostBoundsPose());
        if (vertices.size() != m_boundsVertices.size() ||
            (!vertices.empty() && std::memcmp(vertices.data(), m_boundsVertices.data(),
                                              vertices.size() * sizeof(wb::Vertex)) != 0)) {
            m_boundsVertices = std::move(vertices);
            m_boundsDirty = true;
        }
    }
    bool m_inspection = false;
    void synchronize(QQuickRhiItem *item) override {
        auto *v = static_cast<Viewport *>(item);
        if (m_builderActive != bool(v->builder()))
            m_outlinePipe.reset();
        m_builderActive = bool(v->builder());
        m_builderSelection = v->builderSelectionMesh();
        m_builderSelectionMatrix = v->builderSelectionMatrix();
        m_buildingMesh = v->buildingMesh();
        m_buildingMatrix = v->buildingMatrix();
        m_matrix = v->viewProjection();
        m_shadowQuality = v->shadowQuality();
        m_ghost = v->ghostMesh();
        m_ghostMatrix = v->ghostTransform();
        m_camera = v->camera();
        m_hit = v->hit();
        m_frames = v->frameCounter();
        m_metrics = v->renderMetrics();
        if (v->editor()) {
            m_inspection = v->editor()->inspectionOnly();
            m_requestedScene = v->editor()->scene();
            // Resource-pack replacement still owns its atlas transition. Terrain
            // changes with the same atlas stage separately from the displayed scene.
            if (!m_scene || m_scene->assets != m_requestedScene->assets) {
                m_scene = m_requestedScene;
                m_stagingScene.reset();
                m_stageMeshes.clear();
            }
            m_selectedId = v->editor()->selectedNode();
            m_proxy = v->selectionProxy();
            m_creation = v->editor()->renderCreation();
            updateBounds(*v);
            m_environment = v->editor()->world().environment;
            m_desiredSea = float(v->editor()->seaLevel() + 1);
            m_seaEditing = v->editor()->seaLevelEditing();
            m_blockGrid = v->blockGrid();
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
        u[57] = m_environment.sun;
        u[58] = m_environment.atmosphere;
        u[59] = rhi()->clipSpaceCorrMatrix()(1, 1);
        const auto inverse = view.inverted();
        std::memcpy(u.data() + 60, inverse.constData(), 64);
        for (int i = 0; i < 2; ++i)
            std::memcpy(u.data() + 76 + i * 16, m_shadowSample[i].constData(), 64);
        std::memcpy(u.data() + 108, m_reflectionSample.constData(), 64);
        u[124] = float(std::fmod(m_clock.elapsed() * .001 * m_environment.waveSpeed / 35.f, 3600.));
        u[125] = m_environment.waterWaves ? m_environment.waveStrength / 100.f : 0;
        u[126] = m_environment.waterReflections && m_reflectionReady;
        u[127] = seaSurface();
        u[128] = shadows;
        u[129] = 1.f / m_shadowSizes[0];
        u[130] = reflection;
        u[131] = m_environment.waveDensity / 100.f;
        u[132] = shadowViews[0].bias;
        u[133] = shadowViews[1].bias;
        u[134] = m_environment.cloudDensity / 100.f;
        u[135] = m_environment.cloudSpeed / 100.f;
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
        u[146] = m_environment.water;
        color(148, m_environment.waterFogColor, 1);
        color(152, m_environment.waterSurfaceColor, 1);
        color(156, m_environment.waterReflectionColor, 1);
        color(160, m_environment.waterFoamColor, 1);
        u[166] = float(m_atlas->pixelSize().width());
        u[167] = m_blockGrid;
        u[164] = 1.f / m_shadowSizes[1];
        QMatrix4x4 identity;
        std::memcpy(u.data() + 168, identity.constData(), 64);
        return u;
    }
    static uint64_t meshGpuBytes(const wb::ChunkMesh &mesh) {
        return (mesh.opaque.size() + mesh.transparent.size() + mesh.water.size()) * sizeof(wb::Vertex) +
               mesh.opaqueIndices.size() * sizeof(uint32_t) + mesh.surfaceColorBytes();
    }
    bool upload(const wb::MeshPtr &src, QRhiResourceUpdateBatch *updates) {
        if (m_chunks.contains(src))
            return true;
        GpuChunk dst;
        auto vertices = [&](const std::vector<wb::Vertex> &data, std::unique_ptr<QRhiBuffer> &buffer,
                            int &count) -> bool {
            count = int(data.size());
            if (!count)
                return true;
            const auto bytes = quint32(data.size() * sizeof(wb::Vertex));
            buffer.reset(rhi()->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, bytes));
            return buffer->create();
        };
        if (!vertices(src->opaque, dst.opaque, dst.opaqueCount) ||
            !vertices(src->transparent, dst.transparent, dst.transparentCount) ||
            !vertices(src->water, dst.water, dst.waterCount))
            return false;
        dst.indexCount = int(src->opaqueIndices.size());
        if (dst.indexCount) {
            const auto bytes = quint32(src->opaqueIndices.size() * sizeof(uint32_t));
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
        write(src->opaque, dst.opaque.get());
        write(src->transparent, dst.transparent.get());
        write(src->water, dst.water.get());
        write(src->opaqueIndices, dst.indices.get());
        if (dst.colors) {
            updates->uploadTexture(dst.colors.get(), src->surfaceColors);
            if (src->surfaceColors.width() > 1 || src->surfaceColors.height() > 1)
                updates->generateMips(dst.colors.get());
            m_uploadBytes += src->surfaceColors.sizeInBytes();
        }
        m_chunks.emplace(src, std::move(dst));
        m_uploadedThisFrame.insert(src);
        return true;
    }
    void stageScene(QRhiResourceUpdateBatch *updates) {
        if (m_stagingScene && m_requestedScene && m_stagingScene->epoch != m_requestedScene->epoch) {
            m_stagingScene.reset();
            m_stageMeshes.clear();
        }
        if (m_metrics && m_uploadRetry != m_metrics->uploadRetry.load()) {
            m_uploadRetry = m_metrics->uploadRetry.load();
            m_failedScene.reset();
        }
        if (!m_stagingScene && m_requestedScene != m_scene && m_requestedScene != m_failedScene) {
            m_failedScene.reset();
            m_stagingScene = m_requestedScene;
            m_stageCursor = 0;
            m_stageMeshes.clear();
            std::set<wb::MeshPtr, std::owner_less<wb::MeshPtr>> unique;
            auto add = [&](const wb::MeshPtr &mesh) {
                if (mesh && unique.insert(mesh).second)
                    m_stageMeshes.push_back(mesh);
            };
            for (const auto &mesh : m_stagingScene->chunks)
                add(mesh);
            for (const auto &tile : m_stagingScene->farTiles)
                add(tile.mesh);
            for (const auto &object : m_stagingScene->objects) {
                add(object.mesh);
                for (const auto &lod : object.lods)
                    add(lod);
            }
            for (const auto &cluster : m_stagingScene->clusters)
                add(cluster.mesh);
            uint64_t peak = 0;
            for (const auto &[mesh, gpu] : m_chunks)
                peak += meshGpuBytes(*mesh);
            for (const auto &mesh : m_stageMeshes)
                if (!m_chunks.contains(mesh))
                    peak += meshGpuBytes(*mesh);
            void *device = nullptr;
#ifdef Q_OS_WIN
            if (rhi()->backend() == QRhi::D3D11)
                device = static_cast<const QRhiD3D11NativeHandles *>(rhi()->nativeHandles())->dev;
#endif
            const uint64_t gpuBudget = wb::graphicsMemoryBudget(device);
            if (m_metrics) {
                m_metrics->gpuBudgetBytes = gpuBudget;
                m_metrics->uploadPeakBytes = peak;
            }
            if (peak > gpuBudget) {
                m_failedScene = m_stagingScene;
                m_stagingScene.reset();
                m_stageMeshes.clear();
            }
        }
        if (m_stagingScene) {
            QElapsedTimer elapsed;
            elapsed.start();
            const size_t startBytes = m_uploadBytes;
            while (m_stageCursor < m_stageMeshes.size()) {
                const auto &mesh = m_stageMeshes[m_stageCursor];
                if (!m_chunks.contains(mesh) && m_uploadBytes > startBytes &&
                    (m_uploadBytes - startBytes + meshGpuBytes(*mesh) > 8ull * 1024 * 1024 ||
                     elapsed.elapsed() >= 4))
                    break;
                if (!upload(mesh, updates)) {
                    m_failedScene = m_stagingScene;
                    m_stagingScene.reset();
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
                m_failedScene.reset();
            }
        }
        if (m_metrics) {
            m_metrics->uploadFailed = m_failedScene == m_requestedScene;
            m_metrics->uploadPending = m_scene != m_requestedScene && m_failedScene != m_requestedScene;
        }
        if (m_scene != m_requestedScene && m_failedScene != m_requestedScene)
            update();
    }
    void draw(QRhiCommandBuffer *cb, QRhiBuffer *v, int count, QRhiBuffer *indices = nullptr,
              int indexCount = 0) {
        if (!v || !count)
            return;
        const QRhiCommandBuffer::VertexInput input(v, 0);
        if (indices && indexCount) {
            cb->setVertexInput(0, 1, &input, indices, 0, QRhiCommandBuffer::IndexUInt32);
            cb->drawIndexed(indexCount);
        } else {
            cb->setVertexInput(0, 1, &input);
            cb->draw(count);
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
        m_uploadedThisFrame.clear();
        m_draws = 0;
        auto *updates = rhi()->nextResourceUpdateBatch();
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
            m_chunks.clear();
            atlasBindings();
            updates->uploadTexture(m_atlas.get(), image);
            if (image.width() > 1)
                updates->generateMips(m_atlas.get());
            m_uploadedAssets = assets;
            m_textureReady = true;
        }
        const std::array<int, 2> sizes{1024 << m_shadowQuality, 512 << m_shadowQuality};
        if (sizes != m_shadowSizes) {
            m_chunks.clear();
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
        const bool seaPreview = m_scene && (m_seaEditing || m_desiredSea != m_scene->seaSurface);
        if (seaPreview) {
            const auto area = m_scene->worldArea;
            const QVector3D lo(area.x(), m_desiredSea, area.y());
            const QVector3D hi(area.x() + area.width(), m_desiredSea, area.y() + area.height());
            if (!m_seaPreview || m_seaPreview->lower != lo || m_seaPreview->upper != hi) {
                auto mesh = std::make_shared<wb::ChunkMesh>();
                mesh->lower = lo;
                mesh->upper = hi;
                mesh->center = (lo + hi) * .5f;
                auto vertex = [&](float x, float z) {
                    return wb::Vertex{x, m_desiredSea, z, 0, 1, 0, .2f, .4f, .8f, 1, 0, 0};
                };
                const auto a = vertex(lo.x(), lo.z()), b = vertex(lo.x(), hi.z()), c = vertex(hi.x(), hi.z()),
                           d = vertex(hi.x(), lo.z());
                mesh->water = {a, b, c, a, c, d};
                m_seaPreview = mesh;
                m_reflectionReady = false;
            }
        } else if (m_seaPreview) {
            m_seaPreview.reset();
            m_reflectionReady = false;
        }
        wb::MeshPtr selected;
        QMatrix4x4 selectedTransform;
        m_objectTransforms.clear();
        int objectTriangles = 0, objectLods = 0;
        int batches = 0;
        std::vector<bool> grouped(m_scene ? m_scene->objects.size() : 0);
        if (m_scene && !m_inspection)
            for (const auto &cluster : m_scene->clusters) {
                if (grouped[cluster.members.front()])
                    continue;
                const auto &mesh = cluster.mesh;
                auto transform = objectTransform(m_scene->objects[cluster.members.front()]);
                if (!transform.isIdentity())
                    continue; // Direct structure transforms use individual meshes.
                const QRectF footprint(mesh->lower.x(), mesh->lower.z(), mesh->upper.x() - mesh->lower.x(),
                                       mesh->upper.z() - mesh->lower.z());
                if (footprint.intersects(QRectF(m_scene->exactArea)))
                    continue;
                const float distance = std::max(1.f, (mesh->center - m_camera).length() -
                                                         (mesh->upper - mesh->lower).length() * .5f);
                const float pixels = renderTarget()->pixelSize().height() * .866f / distance;
                if (distance < 80.f || mesh->surfaceError * pixels > std::clamp(distance / 120.f, 1.5f, 5.f))
                    continue;
                for (auto i : cluster.members)
                    grouped[i] = true;
                m_objectTransforms[mesh] = transform;
                objectTriangles += int(mesh->opaqueIndices.size() / 3);
                objectLods += int(cluster.members.size());
                ++batches;
            }
        if (m_scene)
            for (size_t i = 0; i < m_scene->objects.size(); ++i) {
                if (grouped[i])
                    continue;
                const auto &object = m_scene->objects[i];
                QMatrix4x4 transform = objectTransform(object);
                auto mesh = object.mesh;
                const float distance = std::max(1.f, (transform.map(mesh->center) - m_camera).length());
                // Perspective projected geometric error: never simplify the terrain.
                const float pixels = renderTarget()->pixelSize().height() * .866f / distance;
                // A mesh changes as a unit. Use its entire transformed footprint so a
                // building straddling the detail boundary cannot stay exact over far terrain.
                const auto area = QRectF(m_scene->exactArea).adjusted(-.001, -.001, .001, .001);
                bool inside = !m_scene->exactArea.isEmpty();
                for (float x : {mesh->lower.x(), mesh->upper.x()})
                    for (float z : {mesh->lower.z(), mesh->upper.z()}) {
                        const auto corner = transform.map(QVector3D(x, mesh->center.y(), z));
                        inside &= area.contains(QPointF(corner.x(), corner.z()));
                    }
                const bool exact = m_inspection || inside;
                const float scaling = std::max({transform.column(0).toVector3D().length(),
                                                transform.column(1).toVector3D().length(),
                                                transform.column(2).toVector3D().length()});
                if (!exact && !object.lods.empty()) {
                    mesh = object.lods.front();
                    for (const auto &lod : object.lods)
                        if (lod->surfaceError * pixels * scaling < std::clamp(distance / 120.f, 1.5f, 5.f))
                            mesh = lod;
                }
                objectTriangles += int(mesh->opaqueIndices.empty() ? mesh->opaque.size() / 3
                                                                   : mesh->opaqueIndices.size() / 3);
                objectTriangles += int((mesh->transparent.size() + mesh->water.size()) / 3);
                objectLods += mesh != object.mesh;
                if (object.ownerId == m_selectedId && object.placement.id == m_selectedId) {
                    selected = mesh;
                    selectedTransform = transform;
                }
                m_objectTransforms[mesh] = transform;
            }
        if (m_proxy && !selected) {
            for (const auto &p : m_creation.presets)
                if (p.id == m_selectedId && p.enabled)
                    for (const auto &a : m_creation.assets)
                        if (a.id == p.assetId && a.placement == "carve") {
                            selected = m_proxy;
                            selectedTransform = placementMatrix(p);
                            selectedTransform.translate(-a.pivot);
                        }
        }
        if (selected && !wb::visibleMesh(*selected, m_matrix * selectedTransform))
            selected.reset();
        if (m_buildingMesh) {
            m_objectTransforms.clear();
            m_objectTransforms[m_buildingMesh] = m_buildingMatrix;
            selected.reset();
        }
        if (m_builderActive) {
            selected = m_buildingMesh ? wb::MeshPtr{} : m_builderSelection;
            selectedTransform = m_builderSelectionMatrix;
        }
        if (m_ghost)
            m_objectTransforms[m_ghost] = m_ghostMatrix;
        const bool movedObjects = m_objectTransforms != m_lastObjectTransforms;
        if (movedObjects)
            m_shadowReady = m_reflectionReady = false;
        m_lastObjectTransforms = m_objectTransforms;
        const bool shadows = m_scene && m_environment.enabled && m_environment.sun && m_environment.shadows &&
                             m_environment.sunIntensity > 0;
        bool visibleWater = m_environment.water && bool(m_seaPreview);
        if (m_scene && m_environment.water) {
            auto wet = [&](const wb::MeshPtr &mesh) {
                return mesh && !mesh->water.empty() && wb::visibleMesh(*mesh, m_matrix);
            };
            for (const auto &mesh : m_scene->chunks)
                visibleWater |= wet(mesh);
            for (const auto &tile : m_scene->farTiles)
                visibleWater |= wet(tile.mesh);
            for (const auto &[mesh, transform] : m_objectTransforms)
                visibleWater |= !mesh->water.empty() && wb::visibleMesh(*mesh, m_matrix * transform);
        }
        const bool reflection =
            visibleWater && m_environment.waterReflections && m_camera.y() > seaSurface() + .05f;
        std::array<ShadowView, 2> shadowViews{};
        bool updateShadow = false;
        std::array<bool, 2> updateCascades{};
        if (shadows) {
            const auto inverse = m_matrix.inverted();
            const auto far = inverse.map(QVector3D(0, 0, 1));
            const auto forward = (far - m_camera).normalized();
            const float distance =
                std::clamp((m_camera.y() - seaSurface()) / std::max(.1f, -forward.y()), 64.f, 20000.f);
            const auto focus = m_camera + forward * distance;
            const float radius = std::clamp(distance * .65f, 192.f, 4096.f);
            shadowViews[0] = lightView(QRectF(focus.x() - radius, focus.z() - radius, 2 * radius, 2 * radius),
                                       m_shadowSizes[0]);
            shadowViews[1] = lightView(QRectF(m_scene->worldArea), m_shadowSizes[1]);
            updateShadow =
                !m_shadowReady || m_shadowScene != m_scene || m_shadowSun != m_environment.sunDirection();
            for (int i = 0; i < 2; ++i) {
                updateCascades[i] = !m_shadowReady || m_shadowScene != m_scene ||
                                    m_shadowSun != m_environment.sunDirection() ||
                                    m_shadowView[i] != shadowViews[i].view;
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
            mirror.translate(0, 2 * seaSurface(), 0);
            mirror.scale(1, -1, 1);
            reflectedView = m_matrix * mirror;
            reflectedCamera.setY(2 * seaSurface() - m_camera.y());
        }
        // Waves perturb the sampling normal, not scene geometry. A static camera
        // and scene reuse their reflection/shadows indefinitely during animation.
        const bool updateReflection = reflection && (!m_reflectionReady || m_reflectedScene != m_scene ||
                                                     m_reflectedView != reflectedView ||
                                                     m_reflectedEnvironment != m_environment || updateShadow);
        if (updateReflection) {
            m_reflectedView = reflectedView;
            m_reflectionSample = textureMatrix(reflectedView);
            m_reflectionReady = true;
        }
        std::set<wb::MeshPtr, std::owner_less<wb::MeshPtr>> retained;
        std::vector<wb::MeshPtr> visible, reflected;
        std::array<std::vector<wb::MeshPtr>, 2> casters;
        auto isVisible = [&](const wb::MeshPtr &mesh, const QMatrix4x4 &view) {
            auto found = m_objectTransforms.find(mesh);
            return wb::visibleMesh(*mesh, found == m_objectTransforms.end() ? view : view * found->second);
        };
        auto collect = [&](const wb::MeshPtr &mesh) {
            if (!mesh)
                return;
            retained.insert(mesh);
            bool needed = false;
            const bool mainVisible = isVisible(mesh, m_matrix);
            needed |= mainVisible;
            if (updateReflection && isVisible(mesh, reflectedView)) {
                needed = true;
            }
            if (updateShadow)
                for (int i = 0; i < 2; ++i)
                    if (updateCascades[i] && !mesh->opaque.empty() && isVisible(mesh, m_shadowView[i])) {
                        needed = true;
                    }
            if (needed && !upload(mesh, updates)) {
                if (m_metrics)
                    m_metrics->uploadFailed = true;
                return;
            }
            if (mainVisible)
                visible.push_back(mesh);
            if (updateReflection && isVisible(mesh, reflectedView))
                reflected.push_back(mesh);
            if (updateShadow)
                for (int i = 0; i < 2; ++i)
                    if (updateCascades[i] && !mesh->opaque.empty() && isVisible(mesh, m_shadowView[i]))
                        casters[i].push_back(mesh);
        };
        if (m_scene && !m_buildingMesh) {
            for (auto mesh : m_scene->chunks)
                collect(mesh);
            for (const auto &t : m_scene->farTiles)
                collect(t.mesh);
        }
        if (m_seaPreview)
            collect(m_seaPreview);
        for (const auto &[mesh, transform] : m_objectTransforms)
            collect(mesh);
        if (selected && !upload(selected, updates))
            selected.reset();
        if (selected) {
            retained.insert(selected);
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
        retained.insert(m_stageMeshes.begin(), m_stageMeshes.end());
        retained.insert(m_uploadedThisFrame.begin(), m_uploadedThisFrame.end());
        // Staging prepares every LOD for an atomic scene switch. Keep those
        // immutable buffers for the lifetime of the scene: otherwise the next
        // terrain-only edit reuploads all the LODs that weren't drawn this frame.
        if (m_scene) {
            for (const auto &object : m_scene->objects) {
                retained.insert(object.mesh);
                retained.insert(object.lods.begin(), object.lods.end());
            }
            for (const auto &cluster : m_scene->clusters)
                retained.insert(cluster.mesh);
        }
        std::erase_if(m_chunks, [&](const auto &pair) { return !retained.contains(pair.first); });
        rebuildPipelines();
        auto main = sceneUniform(m_matrix, m_camera, false, shadows, shadowViews);
        if (!reflection)
            main[126] = 0;
        updates->updateDynamicBuffer(m_uniform.get(), 0, UniformFloats * 4, main.data());
        if (updateReflection) {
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
            objectUniform[24] = 0; // Brush overlays belong to terrain only.
            objectUniform[165] = 1;
            std::memcpy(objectUniform.data() + 168, transform.constData(), 64);
            updates->updateDynamicBuffer(c.objectUniform.get(), 0, UniformFloats * 4, objectUniform.data());
            if (updateReflection) {
                auto reflectedUniform =
                    sceneUniform(reflectedView, reflectedCamera, true, shadows, shadowViews);
                reflectedUniform[165] = 1;
                std::memcpy(reflectedUniform.data() + 168, transform.constData(), 64);
                updates->updateDynamicBuffer(c.objectReflectionUniform.get(), 0, UniformFloats * 4,
                                             reflectedUniform.data());
            }
            for (int i = 0; i < 2; ++i) {
                if (!updateShadow || !updateCascades[i])
                    continue;
                auto matrix = rhi()->clipSpaceCorrMatrix() * m_shadowView[i] * transform;
                updates->updateDynamicBuffer(c.objectShadowUniform[i].get(), 0, 64, matrix.constData());
            }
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
        cb->resourceUpdate(updates);
        if (updateShadow) {
            for (int i = 0; i < 2; ++i) {
                if (!updateCascades[i])
                    continue;
                cb->beginPass(m_shadows[i].target.get(), Qt::white, {1, 0});
                viewport(cb, m_shadows[i].target.get());
                cb->setGraphicsPipeline(m_shadow.get());
                for (const auto &src : casters[i]) {
                    auto &c = m_chunks.at(src);
                    cb->setShaderResources(c.objectUniform ? c.objectShadowBindings[i].get()
                                           : c.colors      ? m_shadowSurfaceBindings[i].get()
                                                           : m_shadowBindings[i].get());
                    draw(cb, c.opaque.get(), c.opaqueCount, c.indices.get(), c.indexCount);
                }
                cb->endPass();
            }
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
                draw(cb, c.opaque.get(), c.opaqueCount, c.indices.get(), c.indexCount);
            }
        };
        if (updateReflection) {
            cb->beginPass(m_reflection.target.get(), QColor("#202c3b"), {1, 0});
            viewport(cb, m_reflection.target.get());
            if (m_environment.enabled) {
                cb->setGraphicsPipeline(m_reflectSky.get());
                cb->setShaderResources(m_reflectionSkyBindings.get());
                cb->draw(3);
                ++m_draws;
            }
            opaquePass(reflected, true);
            cb->endPass();
            auto *mips = rhi()->nextResourceUpdateBatch();
            mips->generateMips(m_reflection.color.get());
            cb->resourceUpdate(mips);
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
                         occluder.indexCount);
                }
            }
            cb->setGraphicsPipeline(m_maskPipe.get());
            cb->setShaderResources(m_maskBindings.get());
            const auto &c = m_chunks.at(selected);
            draw(cb, c.opaque.get(), c.opaqueCount, c.indices.get(), c.indexCount);
            draw(cb, c.transparent.get(), c.transparentCount);
            draw(cb, c.water.get(), c.waterCount);
            cb->endPass();
        }
        cb->beginPass(renderTarget(), QColor("#202c3b"), {1, 0});
        viewport(cb, renderTarget());
        if (m_environment.enabled) {
            cb->setGraphicsPipeline(m_sky.get());
            cb->setShaderResources(m_skyBindings.get());
            cb->draw(3);
            ++m_draws;
        }
        opaquePass(visible, false);
        if (!m_boundsVertices.empty()) {
            cb->setGraphicsPipeline(m_boundsPipe.get());
            cb->setShaderResources(m_boundsBindings.get());
            draw(cb, m_boundsBuffer.get(), int(m_boundsVertices.size()));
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
        }
        cb->setGraphicsPipeline(m_alpha.get());
        cb->setShaderResources(m_mainBindings.get());
        for (const auto &src : visible) {
            auto &c = m_chunks.at(src);
            cb->setShaderResources(c.objectUniform ? c.objectBindings.get() : m_mainBindings.get());
            draw(cb, c.transparent.get(), c.transparentCount);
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
            m_metrics->seaSurface = int(seaSurface());
            m_metrics->renderedMeshRevision = m_scene ? m_scene->revision : 0;
            m_metrics->renderedSourceRevision = m_scene ? m_scene->sourceRevision : 0;
            size_t bytes = 0;
            for (const auto &[src, c] : m_chunks)
                bytes += (c.opaque ? c.opaque->size() : 0) + (c.transparent ? c.transparent->size() : 0) +
                         (c.water ? c.water->size() : 0) + (c.indices ? c.indices->size() : 0) + c.colorBytes;
            const auto size = m_reflection.color->pixelSize();
            int mipPixels = 0;
            for (QSize mip = size;;
                 mip = QSize(std::max(1, mip.width() / 2), std::max(1, mip.height() / 2))) {
                mipPixels += mip.width() * mip.height();
                if (mip == QSize(1, 1))
                    break;
            }
            const int effectBytes =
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
            m_metrics->residentKiB = int(bytes / 1024);
            m_metrics->draws = m_draws;
            m_metrics->effectKiB = effectBytes / 1024;
            m_metrics->visibleWater = visibleWater;
            if (updateShadow)
                ++m_metrics->shadowUpdates;
            if (updateReflection)
                ++m_metrics->reflectionUpdates;
        }
    }
};
} // namespace
QQuickRhiItemRenderer *createTerrainRenderer() {
    return new Renderer;
}
