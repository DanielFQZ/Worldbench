#pragma once
#include "core/ProjectFormat.h"
#include "core/RegionEdit.h"
#include <QFile>
static void terrainLayerChecks() {
    wb::WorldOptions options; options.width = 128; options.flat = true; options.baseHeight = 10;
    auto world = wb::World::create(options);
    auto image = std::make_shared<wb::HeightmapData>();
    image->width = image->depth = 2; image->values.assign(4, 65535); image->buildBounds();
    wb::TerrainInstance instance;
    instance.id = "editable"; instance.name = "editable"; instance.image = image;
    instance.x = instance.z = -16; instance.width = instance.depth = 33;
    instance.low = 0; instance.high = 24; instance.feather = 0;
    world.heights.instances = {instance};
    const auto pristine = world;
    {
        auto incomplete = pristine;
        incomplete.heights.instances.front().image.reset();
        incomplete.heights.activeTarget = instance.id;
        const auto region = wb::prepareTerrainHeightRegion(incomplete.heights, QRect(-2,-2,5,5), 3);
        check(!region.error.isEmpty() && !region.changed, "region rejects an instance without a heightmap");
    }
    {
        auto scaled=pristine;
        scaled.heights.instances.front().scaleX=scaled.heights.instances.front().scaleZ=10;
        scaled.heights.activeTarget=instance.id;
        const auto region=wb::prepareTerrainHeightRegion(scaled.heights,QRect(-2,-2,5,5),3);
        check(region.error.isEmpty()&&region.changed==33*33,"small scaled instance region visits every native edit sample");
        scaled.apply(region.command,true);
        check(scaled.height(0,0)==27,"scaled instance region has continuous raised surface");
        scaled.apply(region.command,false);
        check(scaled.heights.instances==pristine.heights.instances || !scaled.heights.instances.front().edits,
              "scaled instance region is one reversible edit");
    }
    wb::Hit point{true, 0, 24, 0, {0, 24, 0}, {0, 1, 0}, wb::Grass};
    {
        auto w = pristine;
        wb::TerrainStroke path(w, instance.id);
        auto left = point, right = point;
        left.x = -10;
        right.x = 10;
        check(path.stamp(left, 0, 2, 4, wb::Stone, false) &&
              path.stamp(right, 0, 2, 4, wb::Stone, false), "two distant stamps change terrain");
        check(path.lastStampArea().contains(10, 0) && !path.lastStampArea().contains(-10, 0),
              "preview excludes previous stamp");
        const auto cmd = path.finish("path");
        check(cmd.heightArea.contains(-10, 0) && cmd.heightArea.contains(10, 0),
              "commit covers both ends of the path");
        w.apply(cmd, false);
        check(w.heights == pristine.heights && w.layerCells == pristine.layerCells,
              "one undo restores the entire path");
    }
    for (int tool : {0, 1, 2, 3, 4, 5}) {
        auto w = pristine;
        if (tool == 5) { auto e = std::make_shared<wb::TerrainEdits>(33,33); e->heights.set(16 * 33 + 16, 12); e->updateBounds(); w.heights.instances[0].edits = e; }
        const auto original = w;
        auto hit = point; if (tool == 1) hit.y = 20; if (tool == 5) hit.y = 36;
        wb::TerrainStroke stroke(w, instance.id);
        const bool changed = stroke.stamp(hit, tool, 2, 4, wb::Stone, false);
        // Flatten starts from the target surface, so a uniform terrain is intentionally a no-op.
        if (tool == 1) { check(!changed, "instance flatten starts at selected surface"); continue; }
        check(changed, "all instance tools can write local payload");
        const auto command = stroke.finish("test");
        check(command.editsAfter && command.terrainEditTarget == instance.id && w.overrides.empty(), "local payload does not enter global voxel store");
        check(w.heights.layers.front().deltas->empty() && !w.heights.foundation, "instance brush leaves foundation and compatibility edits unchanged");
        check(w.heights.instances[0].image == image && image->values == std::vector<uint16_t>(4, 65535), "source PNG remains shared and immutable");
        const auto after = w;
        w.apply(command, false);
        check(w.heights == original.heights && w.layerCells == original.layerCells, "one undo restores instance and projected voxels");
        w.apply(command, true);
        check(w.heights == after.heights && w.layerCells == after.layerCells, "redo restores local edits and voxel projection");
    }
    wb::TerrainStroke raised(world, instance.id); check(raised.stamp(point, 0, 2, 4, wb::Stone, false), "raise instance");
    const auto raisedCommand = raised.finish("raise");
    check(world.height(0, 0) == 28 && world.height(10, 10) == 24, "2px source uses one-block local edit grid");
    auto copy = world.heights.instances.front(); copy.id = "copy"; copy.x += 40;
    world.heights.instances.push_back(copy);
    wb::TerrainStroke copyStroke(world, "copy"); auto copiedPoint = point; copiedPoint.x = 40;
    check(copyStroke.stamp(copiedPoint, 0, 1, 4, wb::Stone, false), "copied instance edits independently");
    check(world.height(0, 0) == 28 && world.height(40, 0) == 32, "copy-on-write preserves original instance");
    world.heights.instances.pop_back();
    auto &moved = world.heights.instances[0]; moved.x += 12; moved.rotationY = 90; moved.scaleX = 150;
    check(world.height(12, 0) == 28 && world.height(0, 0) == 24, "height edits move rotate and scale with instance");
    moved.rotationX = 25; moved.rotationZ = -17;
    const auto e = moved.edits;
    auto baked = std::make_shared<wb::HeightmapData>(); baked->width = baked->depth = 33;
    for (int z = 0; z < 33; ++z) for (int x = 0; x < 33; ++x)
        baked->values.push_back(uint16_t(std::lround((24 + e->heights.get(z * 33 + x)) / 32. * 65535)));
    baked->buildBounds();
    auto oracle = moved; oracle.image = baked; oracle.high = 32; oracle.edits.reset();
    for (int z = -25; z <= 25; ++z) for (int x = -10; x <= 35; ++x)
        check(std::abs(moved.apply(-63, x, z) - oracle.apply(-63, x, z)) < .002, "tilted sparse edits equal independent baked-surface ray oracle");
    world = pristine;
    wb::TerrainStroke carve(world, instance.id); check(carve.stamp(point, 2, 2, 4, wb::Stone, false), "carve local hole");
    carve.finish("carve");
    check(world.block(0, 24, 0) == wb::Air && !world.layerCells.empty(), "instance voxel hole reaches authoritative block queries");
    check(!wb::editedTerrainChunks(world).empty(), "instance hole requests far exact patches");
    world.heights.instances[0].x += 16; world.refreshTerrainCells();
    check(world.block(16, 24, 0) == wb::Air && world.block(0, 24, 0) != wb::Air, "moving instance moves hole and removes old projected cells");
    auto upper = instance; upper.id = "upper"; upper.high = 40;
    world.heights.instances.push_back(upper); world.refreshTerrainCells();
    check(world.block(16, 24, 0) == wb::Stone, "lower hole cannot cut upper replacement terrain");
    world.heights.instances.back().enabled = false; world.refreshTerrainCells();
    check(world.block(16, 24, 0) == wb::Air, "hiding upper layer reveals lower hole");
    auto b = point; b.x = -40; b.y = 10;
    wb::TerrainStroke foundation(world, "terrain-foundation");
    check(foundation.stamp(b, 0, 2, 4, wb::Stone, false), "foundation is independently editable"); foundation.finish("foundation");
    check(world.height(-40, 0) == 14 && world.heights.layers.front().deltas->empty(), "foundation edits compose below instances");
    wb::Stroke legacy(world); check(legacy.stamp(b, 0, 1, 1, wb::Stone, false), "compatibility stroke remains available");
    const auto legacyCommand = legacy.finish("legacy");
    check(!legacyCommand.heights.empty() && !legacyCommand.editsAfter, "legacy changes retain their original ownership");
    world.refreshTerrainCells();
    QTemporaryDir temp; QString error;
    const auto path = temp.filePath("layers.wbench");
    check(wb::saveProject(path, pristine, error), "write legacy fixture before migration");
    QFile oldFile(path); check(oldFile.open(QIODevice::ReadOnly), "open old fixture"); const auto oldBytes = oldFile.readAll(); oldFile.close();
    check(wb::saveProject(path, world, error), "save local edit payload in chunked format");
    QFile backup(temp.filePath("layers.pre-v13.wbench")); check(backup.open(QIODevice::ReadOnly) && backup.readAll() == oldBytes, "v9 migration preserves byte-exact backup");
    wb::World loaded; check(wb::loadProject(path, loaded, error), "load instance edit payload");
    check(loaded.heights == world.heights && loaded.layerCells == world.layerCells && loaded.overrides == world.overrides,
          "local edits legacy edits and compiled voxels survive project roundtrip");
    const auto metadata = wb::projectMetadata(world, true); check(metadata["format"].toInt() == 12, "inline metadata marks new format");
    check(wb::decodeProjectMetadata(metadata, loaded, error) && loaded.heights == world.heights && loaded.layerCells == world.layerCells,
          "inline metadata retains instance edits");
    auto broken = metadata; auto defs = broken["terrainEditLayers"].toArray(); auto def = defs[0].toObject();
    def["cellCount"] = def["cellCount"].toInt() + 1; defs[0] = def; broken["terrainEditLayers"] = defs;
    check(!wb::decodeProjectMetadata(broken, loaded, error), "incomplete instance payload fails closed");
}
