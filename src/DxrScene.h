#pragma once
#include <QMatrix4x4>
#include <QtCore/qt_windows.h>
#include <array>
#include <cstdint>
#include <d3d12.h>
#include <memory>
#include <span>

class QImage;

namespace wb {
struct ChunkMesh;

// One scene per D3D12 producer. Call build again (or destroy the scene) only
// after the producer fence completes. The caller owns the command list and
// keeps the shader-visible heap and source buffers valid through submission.
class DxrScene {
  public:
    static constexpr UINT MaxMeshes = 4096;
    static constexpr float Radius = 128.f;
    struct Input {
        ID3D12Resource *buffer; // Immutable upload, also the BLAS cache key
        const ChunkMesh *mesh;
        QMatrix4x4 transform;
        std::span<const std::array<float, 3>> offsets;
        uint32_t colorIndex = 0; // 0 = block atlas, otherwise a surface color page
        uint64_t generation = 0; // Changes when the producer recycles a GPU buffer.
    };
    struct Result {
        D3D12_GPU_VIRTUAL_ADDRESS tlas = 0, metadata = 0;
        uint64_t bytes = 0, instances = 0, triangles = 0;
        uint64_t built = 0, reused = 0, pending = 0, skipped = 0;
    };
    DxrScene(ID3D12Device *device, uint64_t budget);
    ~DxrScene();
    // Release cached acceleration structures and their source buffer references
    // at a completed producer fence, even if no new TLAS will be built.
    void clear();

    // base reserves MaxMeshes raw SRVs for this scene. Metadata is a uint4 per
    // InstanceID: (slot | colorIndex << 16, index byte offset, index stride
    // or 0 for triangle lists, opaque vertex count). The latter doubles as
    // the first vertex of the non-indexed translucent stream. Geometry 0 is
    // opaque unless this count is zero. Mask bit 0 is for light and bit 1 for
    // reflections. A zero TLAS means no rays should be submitted this frame.
    Result build(ID3D12GraphicsCommandList *list, std::span<const Input> input, const QVector3D &camera,
                 D3D12_CPU_DESCRIPTOR_HANDLE base, UINT stride, const QImage *atlas = nullptr);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace wb
