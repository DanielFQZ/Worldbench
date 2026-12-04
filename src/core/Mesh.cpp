#include "Mesh.h"
#include "RenderSupport.h"
#include <algorithm>
#include <bitset>
namespace wb {
std::set<int> editedTerrainChunks(const World &w) {
    std::set<int> ids;
    for (const auto *store : {&w.overrides, &w.layerCells})
        for (const auto &[id, page] : store->pages()) {
            for (const auto &[key, block] : *page) {
                int x, y, z;
                w.decode(key, x, y, z);
                const int height = w.height(x, z);
                const auto actual = w.blockAtHeight(x, y, z, height);
                const auto natural = w.naturalBlock(x, y, z, height);
                auto opaqueCube = [&](Block b) {
                    return !w.isAir(b) && b != Water && w.models[b]->full && !w.models[b]->translucent;
                };
                // Material-only soil changes are represented by the far surface's
                // color page. Keep exact patches only for non-heightfield geometry.
                if (actual == natural || (opaqueCube(actual) && opaqueCube(natural)))
                    continue;
                ids.insert(id);
                // A changed boundary voxel can expose a face in its neighbour.
                for (const auto &offset : {QPoint(-1, 0), QPoint(1, 0), QPoint(0, -1), QPoint(0, 1)}) {
                    const int nx = x + offset.x(), nz = z + offset.y();
                    if (w.contains(nx, y, nz))
                        ids.insert((nz - w.originZ) / 16 * w.chunksX() + (nx - w.originX) / 16);
                }
            }
        }
    return ids;
}
MeshPtr buildChunkMesh(const World &w, int cx, int cz, uint64_t rev, bool creationOnly, bool isolatedAsset,
                       bool omitObjects) {
    auto mesh = std::make_shared<ChunkMesh>();
    mesh->revision = rev;
    mesh->center = {float(cx * 16 + 8), 20, float(cz * 16 + 8)};
    mesh->lower = {float(cx * 16), float(World::MinY), float(cz * 16)};
    mesh->upper = {float(cx * 16 + 16), float(World::MaxY), float(cz * 16 + 16)};
    const int normals[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    const int tri[6] = {0, 1, 2, 0, 2, 3};
    const auto waterColor = surfaceColor(w, Water);
    const bool distantPatch = creationOnly && omitObjects && !isolatedAsset && w.generated;
    std::unordered_map<Block, QVector4D> distantColors;
    // Evaluate procedural heights once for this chunk and its face-neighbour border.
    int heights[18][18];
    for (int z = 0; z < 18; ++z)
        for (int x = 0; x < 18; ++x)
            heights[z][x] = w.height(cx * 16 + x - 1, cz * 16 + z - 1);
    auto blockAt = [&](int x, int y, int z) -> Block {
        if (isolatedAsset) {
            if (!w.contains(x, y, z) || !w.generated)
                return Air;
            const auto it = w.generated->cells.get(w.key(x, y, z));
            return it ? *it : Air;
        }
        const int h = heights[z - cz * 16 + 1][x - cx * 16 + 1];
        return w.blockAtHeight(x, y, z, h);
    };
    // Interior columns are provably invisible only for opaque, cullable base materials.
    // Custom resource models without those guarantees retain the general voxel path.
    bool buriedCull = true;
    std::set<Block> baseMaterials{Grass, Dirt, Stone, Sand, Bedrock};
    if (w.theme.enabled)
        for (const auto &band : w.theme.bands) {
            baseMaterials.insert(band.surface);
            baseMaterials.insert(band.subsurface);
        }
    for (Block b : baseMaterials) {
        const auto &m = *w.models[b];
        buriedCull &= m.full && !m.translucent &&
                      std::all_of(m.faces.begin(), m.faces.end(), [](const auto &f) { return f.cull >= 0; });
    }
    std::bitset<World::MaxY - World::MinY> exceptions[16][16];
    auto mark = [&](int x, int y, int z) {
        x -= cx * 16;
        z -= cz * 16;
        if (x >= 0 && x < 16 && z >= 0 && z < 16 && y >= World::MinY && y < World::MaxY)
            exceptions[z][x].set(y - World::MinY);
    };
    int maxY = std::max(40, w.seaLevel + 1);
    auto markCells = [&](const auto &cells) {
        for (auto [k, v] : cells) {
            if (creationOnly && w.generated && !w.generated->geometryCells.contains(k))
                continue;
            if (distantPatch && w.generated->geometryCells.contains(k))
                continue; // Far assets and their foundations are represented by LOD/surface tiles.
            int x, y, z;
            w.decode(k, x, y, z);
            if (floorDiv(x, 16) == cx && floorDiv(z, 16) == cz)
                maxY = std::max(maxY, y + 1);
            mark(x, y, z);
            for (const auto &n : normals)
                mark(x + n[0], y + n[1], z + n[2]);
        }
    };
    if (!creationOnly)
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                const int gx = cx - w.originX / 16 + dx, gz = cz - w.originZ / 16 + dz;
                if (gx >= 0 && gz >= 0 && gx < w.chunksX() && gz < w.chunksZ())
                    for (const auto *store : {&w.overrides, &w.layerCells})
                        if (const auto *page = store->page(gz * w.chunksX() + gx))
                            markCells(*page);
            }
    if (w.generated)
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                int gx = cx - w.originX / 16 + dx, gz = cz - w.originZ / 16 + dz;
                if (gx < 0 || gz < 0 || gx >= w.chunksX() || gz >= w.chunksZ())
                    continue;
                if (const auto *page = w.generated->cells.page(gz * w.chunksX() + gx))
                    markCells(*page);
            }
    for (int z = cz * 16; z < cz * 16 + 16; ++z)
        for (int x = cx * 16; x < cx * 16 + 16; ++x)
            maxY = std::max(maxY, heights[z - cz * 16 + 1][x - cx * 16 + 1] + 1);
    for (int z = cz * 16; z < cz * 16 + 16; ++z)
        for (int x = cx * 16; x < cx * 16 + 16; ++x) {
            if (!w.contains(x, 0, z))
                continue;
            const int lx = x - cx * 16, lz = z - cz * 16;
            const int surface =
                buriedCull ? std::min({heights[lz + 1][lx + 1], heights[lz][lx + 1], heights[lz + 2][lx + 1],
                                       heights[lz + 1][lx], heights[lz + 1][lx + 2]})
                           : World::MinY;
            for (int y = World::MinY; y < std::min(World::MaxY, maxY); ++y) {
                if (creationOnly && !exceptions[lz][lx].test(y - World::MinY))
                    continue;
                if (y > World::MinY && y < surface && !exceptions[lz][lx].test(y - World::MinY))
                    continue;
                const Block b = blockAt(x, y, z);
                if (b == Air)
                    continue;
                const auto cellKey = w.key(x, y, z);
                if (omitObjects && w.generated && w.generated->objectCells.contains(cellKey) &&
                    !w.explicitOverride(cellKey))
                    continue;
                // Contact foundations are generated geometry used by the
                // surface layer. They are intentionally absent from the
                // independent structure mesh and must not become a second
                // voxel copy in the terrain chunk.
                if (omitObjects && w.generated && w.generated->geometryCells.contains(cellKey) &&
                    !w.generated->objectCells.contains(cellKey) &&
                    !w.generated->heights.contains(w.column(x, z)))
                    continue;
                const auto &m = *w.models[b];
                auto &vertices = b == Water ? mesh->water : m.translucent ? mesh->transparent : mesh->opaque;
                const bool generatedSolid =
                    distantPatch && w.generated->geometryCells.contains(w.key(x, y, z)) &&
                    !w.generated->objectCells.contains(w.key(x, y, z)) && !w.explicitOverride(w.key(x, y, z));
                for (const auto &face : m.faces) {
                    if (distantPatch && !generatedSolid) {
                        // The continuous terrain already represents an undisturbed hillside.
                        // Add its inner lining only where an excavation actually removed a neighbour.
                        if (face.cull < 0)
                            continue;
                        const auto &n = normals[face.cull];
                        const int nx = x + n[0], ny = y + n[1], nz = z + n[2];
                        if (!w.contains(nx, ny, nz))
                            continue;
                        const auto removed = w.generated->cells.get(w.key(nx, ny, nz));
                        if (!removed || *removed != Air || blockAt(nx, ny, nz) != Air ||
                            w.terrainBlock(nx, ny, nz, heights[nz - cz * 16 + 1][nx - cx * 16 + 1]) == Air)
                            continue;
                    }
                    if (!distantPatch && creationOnly && face.normal.y() > .5f &&
                        y == heights[lz + 1][lx + 1] &&
                        (!w.generated || !w.generated->geometryCells.contains(w.key(x, y, z))))
                        continue;
                    if (face.cull >= 0) {
                        const auto &n = normals[face.cull];
                        Block nb = blockAt(x + n[0], y + n[1], z + n[2]);
                        // Movable assets have separate meshes. Keep terrain
                        // contact faces so dragging an asset cannot reveal a hole.
                        const auto neighborKey = w.key(x + n[0], y + n[1], z + n[2]);
                        if (omitObjects && w.contains(x + n[0], y + n[1], z + n[2]) && w.generated &&
                            w.generated->objectCells.contains(neighborKey) &&
                            !w.explicitOverride(neighborKey))
                            nb = Air;
                        const auto &neighbor = *w.models[nb];
                        if (nb != Air && m.hidesFace(neighbor, nb == b))
                            continue;
                    }
                    auto color = b == Water ? waterColor : face.color;
                    if (distantPatch && b != Water) {
                        auto [it, added] = distantColors.try_emplace(b);
                        if (added)
                            it->second = surfaceColor(w, b);
                        color = it->second;
                        color.setW(face.color.w());
                    }
                    for (int t : tri) {
                        const auto &p = face.points[t];
                        const auto &n = face.normal;
                        auto c = color;
                        if (b == Water) {
                            // Encode the column's water depth in the alpha lane.
                            // The water shader turns this into depth-dependent
                            // absorption and shoreline foam; opaque materials
                            // keep their original face alpha unchanged.
                            const int columnHeight = heights[lz + 1][lx + 1];
                            c.setW(std::clamp(float(w.seaLevel - columnHeight) / 64.f, 0.f, 1.f));
                        }
                        vertices.push_back({x + p.x(), y + p.y(), z + p.z(), n.x(), n.y(), n.z(), c.x(),
                                            c.y(), c.z(), c.w(), distantPatch ? -1.f : face.uv[t].x(),
                                            distantPatch ? -1.f : face.uv[t].y()});
                    }
                }
            }
        }
    // JSON elements can overhang their owning cell/chunk (for example leaves).
    // Culling uses the rendered geometry, never just the nominal chunk footprint.
    for (const auto *vertices : {&mesh->opaque, &mesh->transparent, &mesh->water})
        for (const auto &v : *vertices) {
            mesh->lower.setX(std::min(mesh->lower.x(), v.x));
            mesh->lower.setY(std::min(mesh->lower.y(), v.y));
            mesh->lower.setZ(std::min(mesh->lower.z(), v.z));
            mesh->upper.setX(std::max(mesh->upper.x(), v.x));
            mesh->upper.setY(std::max(mesh->upper.y(), v.y));
            mesh->upper.setZ(std::max(mesh->upper.z(), v.z));
        }
    return mesh;
}
} // namespace wb
