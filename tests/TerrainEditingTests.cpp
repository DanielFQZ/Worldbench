#include "core/TerrainSurface.h"
#include "core/MemoryBudget.h"
#include "core/Project.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>
#include <array>
static int checks = 0;
static void check(bool value, const char *message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}
#include "TerrainLayerTests.h"
#include "FullMapRenderTests.h"
static bool covers(const wb::ChunkMesh &mesh, float x, float z, bool water = false) {
    const auto &vertices = water ? mesh.water : mesh.opaque;
    const size_t size = water ? vertices.size() : mesh.opaqueIndices.size();
    for (size_t i = 0; i < size; i += 3) {
        const auto &a = vertices[water ? i : mesh.opaqueIndices[i]];
        const auto &b = vertices[water ? i + 1 : mesh.opaqueIndices[i + 1]];
        const auto &c = vertices[water ? i + 2 : mesh.opaqueIndices[i + 2]];
        const float det = (b.z - c.z) * (a.x - c.x) + (c.x - b.x) * (a.z - c.z);
        if (std::abs(det) < 1e-7f) continue;
        const float u = ((b.z - c.z) * (x - c.x) + (c.x - b.x) * (z - c.z)) / det;
        const float v = ((c.z - a.z) * (x - c.x) + (a.x - c.x) * (z - c.z)) / det;
        if (u >= 0 && v >= 0 && u + v <= 1) return true;
    }
    return false;
}
// Reference contract: preserve explicit edits below the new cap (except an
// explicit fill-holes request). Deliberately scan the entire original column.
static void referenceFlatten(wb::World &w, int x, int z, int target, const wb::BrushOptions &o) {
    const int old = w.heights[w.column(x, z)];
    std::array<wb::Block, 384> blocks;
    std::array<bool, 384> pinned;
    int upper = std::max(old, target);
    for (int y = wb::World::MinY; y < wb::World::MaxY; ++y) {
        blocks[y + 64] = w.terrainBlock(x, y, z, old);
        pinned[y + 64] = w.overrides.contains(w.key(x, y, z));
        if (!w.isAir(blocks[y + 64]) && blocks[y + 64] != wb::Water) upper = std::max(upper, y);
    }
    auto cap = blocks[old + 64];
    if (w.isAir(cap) || cap == wb::Water || !w.models[cap]->full) cap = target <= w.seaLevel + 1 ? wb::Sand : wb::Grass;
    if (!pinned[old + 64]) cap = w.naturalBlock(x, target, z, target);
    w.heights.set(w.column(x, z), target);
    for (int y = wb::World::MinY + 1; y <= upper; ++y) {
        const auto oldBlock = blocks[y + 64];
        if (y < target && !pinned[y + 64]) continue;
        auto block = y == target ? cap : y < target ?
            (o.fillHoles && target - y <= o.fillDepth && w.isAir(oldBlock) ? wb::Stone : oldBlock) :
            (w.isAir(oldBlock) ? oldBlock : w.naturalBlock(x,y,z,target));
        if (w.terrainBlock(x, y, z, target) == block) continue;
        const auto key = w.key(x, y, z);
        if (w.naturalBlock(x, y, z, target) == block) {
            w.overrides.erase(key); w.terrainOverrideKeys.erase(key);
        } else { w.overrides[key] = block; w.terrainOverrideKeys.insert(key); }
    }
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        check(wb::terrainHistoryBudget(512ull << 20) == (32ull << 20) &&
              wb::terrainHistoryBudget(4ull << 30) == (128ull << 20) &&
              wb::terrainHistoryBudget(48ull << 30) == (256ull << 20),
              "raster history follows terrain preference with bounded fallback and ceiling");
        check(wb::terrainMemoryBudget(16ull << 30, 50) == (8ull << 30), "16 GiB host defaults to 8 GiB budget");
        check(wb::terrainMemoryBudget(96ull << 30, 50) == (48ull << 30), "budget arithmetic retains values above 32-bit range");
        check(wb::terrainMemoryBudget(16ull << 30, -1) == wb::terrainMemoryBudget(16ull << 30, 5) &&
                  wb::terrainMemoryBudget(16ull << 30, 101) == wb::terrainMemoryBudget(16ull << 30, 80), "invalid preference values are bounded");
        check(wb::terrainMemoryBudget(0, 50) == 512ull * 1024 * 1024, "hardware query failure uses bounded fallback");
        {
            constexpr auto gib = 1ull << 30;
            const auto normal = wb::interopBudget(16*gib, 14*gib, 4*gib, 0, 0);
            check(normal.geometry > 4*gib && normal.geometry + normal.textures <= 9*gib,
                  "large adapters can use headroom without claiming the reserve");
            const auto pressure = wb::interopBudget(16*gib, 6*gib, 7*gib, 3*gib, gib);
            check(pressure.geometry == 3*gib && pressure.textures == gib, "no eviction or underflow under pressure");
            const auto recovered = wb::interopBudget(16*gib, 14*gib, 7*gib, 3*gib, gib);
            check(recovered.geometry > pressure.geometry && recovered.geometry + recovered.textures <= 10*gib,
                  "recovery only budgets additional free bytes");
            const auto unknown = wb::interopBudget(0, 0, 0, 0, 0);
            check(unknown.geometry + unknown.textures == 2*gib, "bounded DXGI fallback");
        }
        terrainLayerChecks();
        {
            auto w=wb::World::create({128,42,12,17,0,true,128});
            const auto id=QStringLiteral("terrain-foundation");
            auto edits=std::make_shared<wb::TerrainEdits>(128,128);
            edits->heights.set(w.column(0,0),-22);
            edits->heights.set(w.column(1,0),-6);
            edits->updateBounds();
            w.heights.foundation=edits;
            wb::TerrainStroke flatten(w,id);
            flatten.stamp({true,0,-5,0,{}, {0,1,0},wb::Sand},1,2,4,wb::Stone,false);
            check(flatten.stamp({true,1,11,0,{}, {0,1,0},wb::Sand},1,2,4,wb::Stone,false),
                  "flatten submerged terrain");
            const auto cmd=flatten.finish("flatten to sea");
            const int bed=w.height(1,0);
            check(bed<11 && w.layerCells.empty() && wb::editedTerrainChunks(w).empty(),
                  "flooded sculpt does not pin voxel chunks");
            for(int y=bed+1;y<=12;++y)check(w.block(1,y,0)==wb::Water,"continuous water after flatten");
            w.apply(cmd,false);
            check(w.height(1,0)==11 && w.block(1,12,0)==wb::Water,"undo submerged flatten");
            w.apply(cmd,true);
            check(w.height(1,0)==bed && w.block(1,bed+1,0)==wb::Water,"redo submerged flatten");
            wb::TerrainStroke smooth(w,id);
            check(smooth.stamp({true,0,-5,0,{}, {0,1,0},wb::Sand},5,3,4,wb::Stone,false),
                  "smooth a flooded edge");
            smooth.finish("wet smooth");
            check(w.layerCells.empty() && wb::editedTerrainChunks(w).empty(),"no false cavities after smoothing");
            QString error;
            auto legacy=wb::World::create({128,42,12,17,0,true,128});
            check(legacy.applyLayout({{"outside","void"},{"regions",QJsonArray{QJsonObject{
                {"id","center"},{"x",-64},{"z",-64},{"width",128},{"depth",128}}}}},error),"old sea layout");
            auto old=std::make_shared<wb::TerrainEdits>(128,128);
            for(int x=0;x<3;++x)old->heights.set(legacy.column(x,0),-22);
            for(int y=-4;y<=12;++y)old->cells[legacy.key(0,y,0)]=wb::Air;
            for(int y=-4;y<=3;++y)old->cells[legacy.key(1,y,0)]=wb::Air;
            old->cells[legacy.key(0,-9,0)]=wb::Air;
            old->cells[legacy.key(2,7,0)]=wb::Air;
            old->updateBounds();
            legacy.heights.foundation=old;
            legacy.setBlock(2,12,0,wb::Air);
            auto data=wb::projectMetadata(legacy,true);
            wb::World loaded;
            check(wb::decodeProjectMetadata(data,loaded,error,nullptr) && loaded.block(0,12,0)==wb::Air,
                  "new maps retain explicit brush air");
            data.remove("naturalSculptWater");
            check(wb::decodeProjectMetadata(data,loaded,error,nullptr),"open legacy submerged edits");
            for(int x:{0,1})for(int y=-4;y<=12;++y)
                check(loaded.block(x,y,0)==wb::Water,"repair both dry shafts and floating water");
            check(loaded.block(0,-9,0)==wb::Air && loaded.block(2,7,0)==wb::Air &&
                  loaded.block(2,12,0)==wb::Air,"cave, detached air and explicit edit remain intact");
            loaded.seaLevel=-6;
            check(loaded.block(0,0,0)==wb::Air,"repaired columns track sea level");
        }
        wb::WorldOptions options; options.width = 512; options.baseHeight = 24; options.flat = true;
        // Existing material-only records must no longer pin whole exact chunks.
        auto materialOnly = wb::World::create(options);
        materialOnly.setBlock(100, 24, 10, wb::Stone);
        check(wb::editedTerrainChunks(materialOnly).empty(), "surface material edits use distant color pages");
        materialOnly.layerCells[materialOnly.key(101, 23, 10)] = wb::Dirt;
        check(wb::editedTerrainChunks(materialOnly).empty(), "instance soil records do not pin exact terrain");
        const auto pathBlock = materialOnly.intern({"minecraft:dirt_path", {}});
        auto pathModel = std::make_shared<wb::BlockModel>(*materialOnly.models[wb::Dirt]);
        pathModel->full = false;
        materialOnly.models[pathBlock] = pathModel;
        materialOnly.setBlock(100, 24, 10, pathBlock);
        std::set<int> overlays;
        check(wb::editedTerrainChunks(materialOnly, &overlays).empty() && overlays.empty() &&
                  materialOnly.block(100,24,10) == pathBlock, "distant paths keep the continuous hillside and near block");
        materialOnly.setBlock(101, 25, 10, wb::Stone);
        check(wb::editedTerrainChunks(materialOnly, &overlays).empty() && overlays.size() == 1,
              "above-ground additions render separately without a 16 x 16 hole");
        const auto overlay = wb::buildChunkMesh(materialOnly, 6, 0, 1, false, false, true, true);
        check(!overlay->opaque.empty() && overlay->opaque.size() <= 36, "overlay contains only the added block");
        materialOnly.setBlock(100, 20, 10, wb::Air);
        check(!wb::editedTerrainChunks(materialOnly, &overlays).empty() && overlays.empty(),
              "a cavity takes precedence over an overlay on the same page");
        check(!wb::editedTerrainChunks(materialOnly).empty(), "real old cavities retain geometric representation");
        for (int tool : {1, 5}) {
            auto natural = wb::World::create(options);
            for (int z = -8; z <= 8; ++z) for (int x = -8; x <= 8; ++x)
                natural.heights.set(natural.column(x, z), 24 + (x + z + 16) % 7);
            const auto before = natural;
            wb::Stroke stroke(natural);
            check(stroke.stamp({true, 0, 28, 0, {}, {0, 1, 0}, wb::Grass}, tool, 8, 4, wb::Stone, false), "surface brush changes varied ground");
            check(natural.overrides.empty() && wb::editedTerrainChunks(natural).empty(), "surface brush adds only height data, no permanent exact patches");
            for (int z = -8; z <= 8; ++z) for (int x = -8; x <= 8; ++x)
                check(!natural.isAir(natural.block(x, natural.height(x, z) - 1, z)), "surface brush does not create air beneath raised surface");
            natural.apply(stroke.finish("surface"), false);
            check(natural.heights == before.heights && natural.overrides == before.overrides, "surface brush undo restores original data");
        }
        auto w = wb::World::create(options);
        w.setBlock(100, 30, 10, wb::Glass);
        const auto original = w;
        const int page = (10 - w.originZ) / 16 * w.chunksX() + (100 - w.originX) / 16;
        check(w.overrides.page(page) == original.overrides.page(page), "snapshot shares voxel pages");
        w.setBlock(100, 30, 10, wb::Stone);
        check(w.overrides.page(page) != original.overrides.page(page) && original.block(100, 30, 10) == wb::Glass,
              "write detaches only modified page and preserves old snapshot");
        w.setBlock(111, 24, 10, wb::Air);
        const auto patches = wb::editedTerrainChunks(w);
        check(patches.contains(page) && patches.contains(page + 1), "boundary edit includes neighbour faces");
        const auto tiles = wb::planSurfaceTiles(w);
        const auto found = std::find_if(tiles.begin(), tiles.end(), [](const auto &t) { return t.area.contains(100, 10); });
        check(found != tiles.end(), "fixture contains edited surface tile");
        const auto tile = *found;
        const auto materials = wb::surfaceMaterials(w);
        auto before = wb::buildSurfaceMesh(w, tile, materials, 1);
        check(covers(*before, 100.25f, 10.25f), "fixture surface covers edited column");
        auto painted = w;
        painted.setBlock(102,24,10,wb::Stone);
        auto paintTile = tile;
        paintTile.mesh = before;
        const auto repainted = wb::recolorSurface(painted,paintTile,materials,8);
        const auto independent = wb::buildSurfaceMesh(painted,tile,materials,9);
        check(repainted && repainted->surfaceColors == independent->surfaceColors &&
              repainted->opaqueIndices == independent->opaqueIndices &&
              repainted->surfaceGeometry == before->surfaceGeometry,
              "repainting matches full terrain without replacing immutable GPU geometry");
        const std::vector<QRect> cuts{{96, 0, 16, 16}};
        auto after = wb::buildSurfaceMesh(w, tile, materials, 2, 1.f, nullptr, {}, cuts);
        check(!covers(*after, 100.25f, 10.25f) && after->editCutouts == cuts,
              "far height surface cannot cover authoritative edited chunk");
        auto exact = wb::buildChunkMesh(w, 6, 0, 2, false, false, true);
        check(!exact->opaque.empty(), "replacement chunk contains edited block geometry");
        w.seaLevel = 40;
        auto wet = wb::buildSurfaceMesh(w, tile, materials, 3, 1.f, nullptr, {}, cuts);
        check(!covers(*wet, 100.25f, 10.25f, true), "water belongs to replacement chunk without double cover");
        wb::PcgGraph graph; graph.id = "material"; graph.nodes = {{"out", "output_surface", {}}};
        wb::PcgVolume volume; volume.id = "volume"; volume.graphId = graph.id;
        volume.min = {-32, -64, -32}; volume.max = {32, 200, 32};
        w.creation.graphs = {graph}; w.creation.volumes = {volume};
        wb::Command distant; distant.heights = {{w.column(100, 10), 0, 3}};
        check(!wb::creationAffectedByTerrain(w, distant), "distant height edit preserves unrelated PCG");
        wb::Command inside; inside.heights = {{w.column(0, 0), 0, 3}};
        check(wb::creationAffectedByTerrain(w, inside), "intersecting height edit invalidates PCG");
        wb::Command paint; paint.cells = {{w.key(0, 24, 0), -1, wb::Stone, false, true}};
        check(!wb::creationAffectedByTerrain(w, paint), "terrain paint beneath generated material needs no regeneration");
        paint.cells[0].terrainAfter = false;
        check(wb::creationAffectedByTerrain(w, paint), "explicit placement can invalidate scatter occupancy");
        QString error; check(w.rebuildCreation(error), "creation fixture builds");
        const auto oldGenerated = w.generated;
        w.heights.set(w.column(100, 10), 27);
        auto oracle = w; check(oracle.rebuildCreation(error), "full regeneration oracle builds");
        check(oracle.generated->cells == oldGenerated->cells && oracle.generated->heights == oldGenerated->heights,
              "dependency skip equals independent full regeneration");
        wb::StructureAsset tree; tree.id = "tree"; tree.name = "tree"; tree.category = "open";
        tree.width = tree.depth = 7; tree.height = 10; tree.pivot = {3, 0, 3};
        tree.blocks.push_back({3, 0, 3, "minecraft:stone"});
        w.creation.assets = {tree};
        w.creation.graphs[0].nodes = {{"trees", "output_scatter", {{"assetId", tree.id}}}};
        wb::Command halo; halo.heights = {{w.column(65, 0), 0, 2}};
        check(!wb::creationAffectedByTerrain(w, halo), "default scale does not invalidate theoretical eightfold footprint");
        w.creation.graphs[0].nodes[0].parameters["maxScale"] = 8;
        check(wb::creationAffectedByTerrain(w, halo), "configured large scatter footprint remains dependent");
        w.creation.graphs[0].nodes[0].parameters["maxScale"] = 1;
        check(w.rebuildCreation(error), "scatter oracle fixture builds");
        const auto scatter = w.generated;
        w.heights.set(w.column(100, 10), 28);
        auto scatterOracle = w; check(scatterOracle.rebuildCreation(error), "scatter full regeneration builds");
        check(scatterOracle.generated->cells == scatter->cells && scatterOracle.generated->scatterPoints == scatter->scatterPoints,
              "default-scale dependency skip matches full scatter regeneration");
        QTemporaryDir temp; const auto path = temp.filePath("pages.wbench");
        check(wb::saveProject(path, w, error), "paged edits save");
        wb::World loaded; check(wb::loadProject(path, loaded, error), "paged edits reopen");
        check(loaded.overrides == w.overrides && loaded.heights == w.heights, "paged edits retain legacy file semantics");
        for (bool theme : {false, true}) for (bool fill : {false, true}) for (int sea : {-60, 30}) {
            auto original = wb::World::create(options); original.seaLevel = sea; original.theme.enabled = theme;
            original.theme.bands = {{-63, "deep soil", wb::Grass, wb::Sand, 32}};
            for (int z = -1; z <= 1; ++z) for (int x = -1; x <= 1; ++x) {
                original.heights.set(original.column(x, z), 24 + 4 * x + z);
                original.setBlock(x, -20, z, wb::Air); // A deep cave must remain empty.
                original.setBlock(x, 16, z, wb::Air);
                original.setBlock(x, 22, z, wb::Glass);
                original.setBlock(x, 38, z, wb::Planks); // Floating geometry must be lowered.
            }
            auto actual = original, expected = original;
            wb::BrushOptions brush; brush.fillHoles = fill; brush.fillDepth = 40;
            wb::Stroke stroke(actual);
            stroke.stamp({true, 0, 21, 0, {0, 21, 0}, {0, 1, 0}, wb::Grass}, 1, 1, 4, wb::Stone, false, brush);
            for (auto p : {QPoint(0, 0), QPoint(-1, 0), QPoint(1, 0), QPoint(0, -1), QPoint(0, 1)}) {
                const int h = original.heights[original.column(p.x(), p.y())];
                referenceFlatten(expected, p.x(), p.y(), h + std::clamp(21 - h, -4, 4), brush);
            }
            check(actual.heights == expected.heights && actual.overrides == expected.overrides &&
                  actual.terrainOverrideKeys == expected.terrainOverrideKeys,
                  "bounded reshape matches full-column oracle with cave, water, theme, material and floating blocks");
            actual.apply(stroke.finish("flatten oracle"), false);
            check(actual.heights == original.heights && actual.overrides == original.overrides,
                  "optimized reshape preserves exact undo");
        }
        fullMapRenderChecks();
        std::cout << "PASS " << checks << " terrain editing checks\n";
        return 0;
    } catch (const std::exception &e) { std::cerr << "FAIL " << e.what() << " after " << checks << " checks\n"; return 1; }
}
