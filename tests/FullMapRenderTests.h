#pragma once
#include "core/FullMapRender.h"
static void fullMapRenderChecks() {
    wb::WorldOptions setup;
    setup.width = 512;
    setup.depth = 256;
    setup.flat = true;
    setup.baseHeight = 20;
    setup.seaLevel = -60;
    auto world = wb::World::create(setup);
    world.environment.water = false;
    wb::FullMapRenderOptions options;
    options.width = 128;
    options.height = 96;
    options.samples = 1;
    options.workers = 1;
    options.camera = {155, 46, 24};
    QMatrix4x4 view, projection;
    view.lookAt(options.camera, {150, 20, 0}, {0, 1, 0});
    projection.perspective(60, 128.f / 96, .1f, 4000);
    options.viewProjection = projection * view;
    std::atomic_bool cancel = false;
    int last = -1;
    const auto first = wb::renderFullMap(world, options, cancel, [&](int p) {
        check(p >= last, "render progress never reverses");
        last = p;
    });
    check(first.error.isEmpty() && !first.image.isNull() && last == 100 && first.chunksBuilt > 0,
          "full-map render includes non-indexed native opaque geometry");
    int hits = 0;
    const auto inverse = options.viewProjection.inverted();
    for (int y = 0; y < options.height; y += 3)
        for (int x = 0; x < options.width; x += 3) {
            const auto far = inverse * QVector4D((x + .5f) / options.width * 2 - 1,
                                                 1 - (y + .5f) / options.height * 2, 1, 1);
            const auto ray = (far.toVector3DAffine() - options.camera).normalized();
            const auto hit = world.raycast(options.camera, ray, 4000);
            const bool colored = first.image.pixelColor(x, y) != QColor("#1f2c39");
            check(hit.valid == colored, "render silhouette matches independent voxel raycast oracle");
            hits += colored;
        }
    check(hits > 600, "full-map image is populated terrain rather than clear color");
    options.workers = 4;
    const auto parallel = wb::renderFullMap(world, options, cancel);
    check(parallel.image == first.image, "screen tiles and multiple workers preserve identical image");
    auto manyTiles = options;
    manyTiles.width = manyTiles.height = 192;
    int notifications = 0;
    last = 0;
    const auto progressResult = wb::renderFullMap(world, manyTiles, cancel, [&](int p) {
        check(p > last, "parallel progress never duplicates or reverses");
        ++notifications;
        last = p;
    });
    check(!progressResult.image.isNull() && last == 100 && notifications <= 100,
          "parallel progress notification count is bounded");
    world.setBlock(150, 21, 0, wb::Planks);
    world.setBlock(150, 22, 0, wb::Planks);
    const auto detail = wb::renderFullMap(world, options, cancel);
    check(detail.error.isEmpty() && detail.image != first.image,
          "single-block distant feature is not dropped by viewport LOD");
    world.environment.enabled = true;
    world.environment.clouds = false;
    world.setBlock(150, 24, 0, wb::Glass);
    world.seaLevel = 23;
    world.environment.water = true;
    const auto water = wb::renderFullMap(world, options, cancel);
    check(water.error.isEmpty() && !water.image.isNull() && water.rays > detail.rays,
          "full precision shadow reflection transparency and water render");
    cancel = true;
    world.environment.skyTexturePath = "missing-sky.hdr";
    const auto stopped = wb::renderFullMap(world, options, cancel);
    check(stopped.cancelled && stopped.image.isNull() && stopped.error.isEmpty(),
          "cancelled render skips even loading the sky");
    world.environment.skyTexturePath.clear();
    cancel = false;
    options.width = 9000;
    check(!wb::renderFullMap(world, options, cancel).error.isEmpty(),
          "render rejects oversized output before allocation");
    options.width = 128;
    auto bad = std::make_shared<wb::BlockModel>(*world.models[wb::Stone]);
    bad->faces.front().points[0].setX(40);
    world.models[wb::Stone] = bad;
    const auto oversized = wb::renderFullMap(world, options, cancel);
    check(!oversized.error.isEmpty() && oversized.image.isNull(),
          "unsupported model extent fails without partial image");
}
