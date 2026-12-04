#pragma once
#include "World.h"
#include <QImage>
#include <atomic>
namespace wb {
struct FullMapRenderOptions {
    int width = 1280, height = 720, samples = 4, workers = 4;
    QMatrix4x4 viewProjection;
    QVector3D camera;
    double time = 0;
};
struct FullMapRenderResult {
    QImage image;
    QString error;
    bool cancelled = false;
    qint64 milliseconds = 0;
    uint64_t chunksBuilt = 0, rays = 0, peakCacheBytes = 0;
};
// Exact discrete Minecraft block/model geometry, independent of viewport residency/LOD.
// Each worker has a bounded lazy mesh/BVH cache; all primary/shadow/reflection
// queries share the same frozen world. No file is written until completion.
// Environment shading is a CPU approximation, not a game/shader-pack image.
FullMapRenderResult renderFullMap(const World &, const FullMapRenderOptions &, std::atomic_bool &cancel,
                                  const std::function<void(int)> &progress = {});
} // namespace wb
