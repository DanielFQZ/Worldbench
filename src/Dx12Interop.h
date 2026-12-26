#pragma once
#include "core/Mesh.h"
#include <QMatrix4x4>
#include <QSize>
#include <memory>
#include <span>

class QRhi;
class QRhiTexture;

namespace wb {
// Render-thread D3D12 producer and same-adapter QRhi D3D11 consumer.
// The host retains authoritative picking and falls back to Qt during streaming.
class Dx12Interop {
  public:
    static constexpr size_t MaxMeshes = 16384;
    static constexpr size_t MaxInstances = 262144;
    static constexpr uint64_t FrameBytes = 8 * 1024 * 1024;
    enum class Limit { None, Geometry, Texture, Draw };
    struct Stats {
        Limit limit = Limit::None;
        uint64_t geometryBudget = 0, textureBudget = 0, localBudget = 0, localUsage = 0;
        bool wicked = false, raytracing = false, dxrReady = false, dxrPresented = false;
        uint64_t rayFrames = 0, rayDraws = 0, rayBytes = 0, rayInstances = 0, rayTriangles = 0;
        uint64_t rayBuilt = 0, rayReused = 0, rayPending = 0, raySkipped = 0;
        int waitMicros = 0;
        uint64_t instanceDraws = 0, recycled = 0, spareBytes = 0;
        uint64_t frames = 0, copies = 0, uploadBytes = 0, residentBytes = 0;
        uint64_t uploads = 0, reuses = 0, dropped = 0, busy = 0;
        uint64_t textureBytes = 0, textureUploads = 0, completeCopies = 0;
        uint64_t drawCalls = 0, transparentDraws = 0, waterDraws = 0, postDraws = 0;
        uint64_t lineDraws = 0;
        uint64_t shadowDraws = 0, reflectionDraws = 0, skyDraws = 0, mipDispatches = 0;
        // Last submission only. uploadBytes counts streamed geometry and texture
        // traffic. Constants and instance offsets are tracked separately.
        uint64_t pending = 0, frameDropped = 0, frameUploadBytes = 0, frameDynamicBytes = 0;
        uint64_t visibleMeshes = 0, drawnMeshes = 0, effectMeshes = 0, drawnEffectMeshes = 0;
    };
    explicit Dx12Interop(QSize size = QSize(512, 288));
    ~Dx12Interop();
    Dx12Interop(const Dx12Interop &) = delete;
    Dx12Interop &operator=(const Dx12Interop &) = delete;

    // Submit main draws first. Separate entries may share a mesh with different
    // instance offsets for each off-camera cascade and reflection.
    enum PassMask : uint8_t {
        MainPass = 1,
        ReflectionPass = 2,
        NearShadowPass = 4,
        FarShadowPass = 8,
        RayPass = 16,
        AllPasses = 31,
        Preload = 32 // Immutable upcoming meshes, never drawn in this frame.
    };
    struct Draw {
        QMatrix4x4 transform;
        std::span<const std::array<float, 3>> offsets;
        bool water = true;
        uint8_t passes = AllPasses;
    };
    // The pending size takes effect after the last consumer copy. Invalid
    // dimensions leave the previous target and cached geometry intact.
    bool setOutputSize(QSize pixels);
    // Configure only between frames. Drop the old device after removing the
    // host's texture bindings. A failed mode is retried on an explicit switch.
    void configure(bool enable, bool wicked, bool dxr, bool immediate);
    // The host increments each version on camera, light or content changes.
    // Zero always redraws, for callers without a persistent scene.
    void setEffects(uint64_t nearId, uint64_t farId, uint64_t mirrorId) {
        versions = {nearId, farId, mirrorId};
    }
    void setAntialias(bool aa) { antialias = aa; }
    bool wantsRays() const { return enabled && wantRays; }
    bool requested() const { return enabled; }
    void probe(QRhi *rhi, std::span<const MeshPtr> visible, const QMatrix4x4 &viewProjection,
               std::span<const Draw> draws = {}, const QImage *atlas = nullptr,
               std::span<const float> scene = {}, std::shared_ptr<const SeaExclusion> seaMask = {},
               const QImage *sky = nullptr, uint64_t token = 0, std::span<const float> post = {},
               std::span<const Vertex> lines = {}, std::span<const Vertex> fills = {},
               const QImage *mapTint = nullptr);
    // Polling never blocks or queues an extra draw. Token and completeness
    // describe the copied texture, even while a later frame is on the GPU.
    void poll();
    QRhiTexture *output() const;
    bool outputComplete() const;
    uint64_t outputToken() const;
    Stats stats() const;
    bool available() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
    QSize size;
    std::array<uint64_t, 3> versions{};
    bool enabled = false, useWicked = false, wantRays = false, sameFrame = false, antialias = false;
};
} // namespace wb
