#include "SceneSurface.h"
#include "BlockLight.h"
#include "LiquidSurface.h"
#include "Mesh.h"
#include "MemoryBudget.h"
#include "RenderSupport.h"
#include <QMatrix4x4>
#include <meshoptimizer.h>
#include <numeric>
#include <stdexcept>
#include <set>
#include <optional>

namespace wb {
namespace {
constexpr int normals[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
constexpr int triangles[6] = {0, 1, 2, 0, 2, 3};
void bounds(ChunkMesh &mesh) {
    mesh.lower = {1e9f, 1e9f, 1e9f};
    mesh.upper = {-1e9f, -1e9f, -1e9f};
    for (const auto *list : {&mesh.opaque, &mesh.transparent, &mesh.water})
        for (const auto &v : *list)
            for (int a = 0; a < 3; ++a) {
                const float p = a == 0 ? v.x : a == 1 ? v.y : v.z;
                mesh.lower[a] = std::min(mesh.lower[a], p);
                mesh.upper[a] = std::max(mesh.upper[a], p);
            }
    mesh.center = (mesh.lower + mesh.upper) * .5f;
}
template <class Sample>
void cellMesh(const World &w, ChunkMesh &mesh, int x, int y, int z, Block b, Sample sample, HazeBins *haze = nullptr) {
    if (w.isAir(b))
        return;
    const auto &model = *w.models[b];
    const bool water = isWaterBlock(w, b);
    const float cellHeight = liquidCellHeight(w, b, x, y, z, sample);
    auto &out = water ? mesh.water : model.translucent ? mesh.transparent : mesh.opaque;
    constexpr size_t maxVertices = 128ull * 1024 * 1024 / sizeof(Vertex);
    size_t count = mesh.opaque.size() + mesh.transparent.size() + mesh.water.size();
    const auto start = out.size();
    for (const auto &face : model.faces) {
        float base = 0;
        if (face.cull >= 0) {
            const auto &n = normals[face.cull];
            Block nb = sample(x + n[0], y + n[1], z + n[2]);
            base = faceBase(w, b, cellHeight, nb, x+n[0], y+n[1], z+n[2], n[1] == 0, sample);
            if (base >= cellHeight)
                continue;
        }
        const auto n = face.unshaded ? QVector3D(0, 1, 0) : face.normal;
        const float material = Vertex::material(model, face);
        count += std::size(triangles);
        if (count > maxVertices)
            throw std::runtime_error("单资产显示网格超过128MiB预算");
        const auto c=water?w.waterVertex(face.color,x,z):w.tintFace(face.color,face.tint,x,z);
        for (int t : triangles) {
            const auto &p = face.points[t];
            const float py = base + (cellHeight - base) * p.y();
            out.push_back({x + p.x(), y + py, z + p.z(), n.x(), n.y(), n.z(), c.x(), c.y(), c.z(), material,
                           face.uv[t].x(), face.uv[t].y()});
        }
    }
    if (haze && model.emission > 0 && (out.size() != start || model.faces.empty()))
        haze->add(w,b,x,y,z,model.emission);
}
// A one-block light can be smaller than the allowed geometric error.
// Keep emitters and a sparse set of the brightest receivers per 4-cell region.
size_t simplifyGeometry(unsigned *out, const std::vector<unsigned> &indices,
                        const std::vector<Vertex> &vertices, size_t target,
                        float tolerance, float &error, bool opaque) {
    std::vector<unsigned char> locked;
    if (opaque) {
        std::map<std::tuple<int,int,int>,std::pair<float,size_t>> peaks;
        for (size_t i=0;i<vertices.size();++i) {
            const auto &v=vertices[i];
            float tag=std::abs(v.a);
            if (v.a>Vertex::Incident) {
                auto &peak=peaks[{int(std::floor(v.x*.25f)),int(std::floor(v.y*.25f)),int(std::floor(v.z*.25f))}];
                const float strength=Vertex::incident(v.a).lengthSquared();
                if (strength>peak.first) peak={strength,i};
                continue;
            }
            if (tag<=1 || tag>=Vertex::Incident || tag==Vertex::SurfacePage) continue;
            if (locked.empty()) locked.resize(vertices.size());
            locked[i]=meshopt_SimplifyVertex_Lock;
        }
        if (!peaks.empty() && locked.empty()) locked.resize(vertices.size());
        for (const auto &[key,peak]:peaks)
            locked[peak.second]=meshopt_SimplifyVertex_Lock;
    }
    return meshopt_simplifyWithAttributes(out,indices.data(),indices.size(),&vertices[0].x,
        vertices.size(),sizeof(Vertex),nullptr,0,nullptr,0,locked.empty()?nullptr:locked.data(),
        target,tolerance,meshopt_SimplifyLockBorder,&error);
}

void simplifyPart(const World &w, std::vector<Vertex> &v, std::vector<uint32_t> &outputIndices, float ratio,
                  float error, float &surfaceError, bool blended = false) {
    if (v.empty())
        return;
    // Resolve atlas texels to colors before changing topology. Distant LODs
    // must not interpolate UVs across unrelated blocks in the resource atlas.
    const QImage atlas = w.assets ? w.assets->atlas : QImage{};
    for (size_t face = 0; face < v.size(); face += 6) {
        QVector3D color(1, 1, 1);
        if (v[face].u >= 0 && !atlas.isNull()) {
            float u0 = 1, v0 = 1, u1 = 0, v1 = 0;
            for (size_t i = face; i < std::min(face + 6, v.size()); ++i) {
                u0 = std::min(u0, v[i].u);
                u1 = std::max(u1, v[i].u);
                v0 = std::min(v0, v[i].v);
                v1 = std::max(v1, v[i].v);
            }
            QVector3D sum;
            float weight = 0;
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x) {
                    auto c =
                        atlas.pixelColor(std::clamp(int((u0 + (u1 - u0) * (x + .5f) / 4) * atlas.width()), 0,
                                                    atlas.width() - 1),
                                         std::clamp(int((v0 + (v1 - v0) * (y + .5f) / 4) * atlas.height()), 0,
                                                    atlas.height() - 1));
                    const float a = c.alphaF();
                    sum += QVector3D(c.redF(), c.greenF(), c.blueF()) * a;
                    weight += a;
                }
            if (weight > 0)
                color = sum / weight;
        }
        for (size_t i = face; i < std::min(face + 6, v.size()); ++i) {
            v[i].r *= color.x();
            v[i].g *= color.y();
            v[i].b *= color.z();
            v[i].u = v[i].v = -1;
            // Store the signs of the corner relative to its cube centre
            // in the unused UV of unit emissive LOD faces. This is local
            // to the prototype, including after an instance translation.
            if (!blended && v[i].a>1.f && v[i].a<=Vertex::Magma && face+5<v.size()) {
                const auto &p=v[face], &q=v[face+2];
                const float x=2*v[i].x-p.x-q.x+p.nx;
                const float y=2*v[i].y-p.y-q.y+p.ny;
                const float z=2*v[i].z-p.z-q.z+p.nz;
                if (std::abs(std::abs(x)-1)<.001f && std::abs(std::abs(y)-1)<.001f &&
                    std::abs(std::abs(z)-1)<.001f)
                    v[i].u=-2.f-float((x>0)+2*(y>0)+4*(z>0));
            }
            // Alpha-tested sheets lose the cutout at distance. Closed
            // transparent volumes still need their original material tag.
            if (!blended)
                v[i].a = std::abs(v[i].a);
        }
    }
    // Distant colors are averaged at welded positions. Keeping every atlas
    // color boundary as a topology seam would lock most voxel edges.
    std::vector<unsigned> remap(v.size()), indices(v.size());
    // Keep emissive boundaries when welding, so lamps cannot light an entire wall.
    // Keep corners sharp on transparent surfaces. Smoothing across a
    // right angle would flip the entering/exiting test inside a visible face.
    meshopt_Stream streams[] = {{&v[0].x, 12, sizeof(Vertex)}, {&v[0].a, 2*sizeof(float), sizeof(Vertex)},
                               {&v[0].nx, 12, sizeof(Vertex)}};
    size_t unique = meshopt_generateVertexRemapMulti(remap.data(), nullptr, v.size(), v.size(), streams,
                                                    blended ? 3 : 2);
    std::vector<Vertex> welded(unique);
    meshopt_remapVertexBuffer(welded.data(), v.data(), v.size(), sizeof(Vertex), remap.data());
    meshopt_remapIndexBuffer(indices.data(), nullptr, v.size(), remap.data());
    std::vector<unsigned> contributions(unique);
    for (auto &vertex : welded)
        vertex.r = vertex.g = vertex.b = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        auto &vertex = welded[remap[i]];
        vertex.r += v[i].r;
        vertex.g += v[i].g;
        vertex.b += v[i].b;
        ++contributions[remap[i]];
    }
    for (size_t i = 0; i < unique; ++i) {
        welded[i].r /= contributions[i];
        welded[i].g /= contributions[i];
        welded[i].b /= contributions[i];
    }
    v = std::move(welded);
    outputIndices.resize(indices.size());
    float achieved = 0;
    size_t count = simplifyGeometry(outputIndices.data(),indices,v,
        std::max(size_t(36),size_t(indices.size()*ratio)/3*3),error,achieved,!blended);
    if (count < 3) {
        outputIndices = indices;
        count = indices.size();
        achieved = 0;
    }
    outputIndices.resize(count);
    surfaceError =
        std::max(surfaceError, achieved * meshopt_simplifyScale(&v[0].x, v.size(), sizeof(Vertex)));
    // Accumulate smooth normals only for the reduced representation.
    for (auto &vertex : v)
        vertex.nx = vertex.ny = vertex.nz = 0;
    for (size_t i = 0; i < count; i += 3) {
        auto &a = v[outputIndices[i]], &b = v[outputIndices[i + 1]], &c = v[outputIndices[i + 2]];
        auto n = QVector3D::crossProduct(QVector3D(b.x - a.x, b.y - a.y, b.z - a.z),
                                         QVector3D(c.x - a.x, c.y - a.y, c.z - a.z));
        for (auto *p : {&a, &b, &c}) {
            p->nx += n.x();
            p->ny += n.y();
            p->nz += n.z();
        }
    }
    for (auto &p : v) {
        auto n = QVector3D(p.nx, p.ny, p.nz).normalized();
        p.nx = n.x();
        p.ny = n.y();
        p.nz = n.z();
    }
    // Compact the vertex buffer as well as the triangle list.
    std::vector<Vertex> compact(v.size());
    size_t used = meshopt_optimizeVertexFetch(compact.data(), outputIndices.data(), count, v.data(), v.size(),
                                              sizeof(Vertex));
    compact.resize(used);
    v = std::move(compact);
}

MeshPtr simplify(const World &w, const MeshPtr &source, float ratio, float error) {
    auto mesh = std::make_shared<ChunkMesh>(*source);
    simplifyPart(w, mesh->opaque, mesh->opaqueIndices, ratio, error, mesh->surfaceError);
    // Alpha and water passes take triangle lists. Keep their material class
    // while reducing their geometry under the same LOD rule as opaque blocks.
    for (auto *part : {&mesh->transparent, &mesh->water}) {
        if (part->empty())
            continue;
        std::vector<uint32_t> indices;
        simplifyPart(w, *part, indices, ratio, error, mesh->surfaceError, part == &mesh->transparent);
        std::vector<Vertex> triangles;
        triangles.reserve(indices.size());
        for (uint32_t i : indices)
            triangles.push_back((*part)[i]);
        *part = std::move(triangles);
    }
    return mesh;
}
// Subsequent opaque levels decimate the welded, tinted mesh from the previous
// level. No atlas lookup or seam welding is repeated. Error is in world units.
MeshPtr nextLevel(const MeshPtr &previous, float ratio, float tolerance) {
    auto &src = previous->opaque;
    auto &indices = previous->opaqueIndices;
    if (indices.size() <= 24)
        return previous;
    auto mesh = std::make_shared<ChunkMesh>();
    mesh->lower = previous->lower;
    mesh->upper = previous->upper;
    mesh->center = previous->center;
    mesh->emitters = previous->emitters;
    mesh->revision = previous->revision;
    mesh->opaqueIndices.resize(indices.size());
    float error = 0;
    auto count = simplifyGeometry(mesh->opaqueIndices.data(),indices,src,
        std::max(size_t(24),size_t(indices.size()*ratio)/3*3),tolerance,error,true);
    if (count < 3 || count >= indices.size())
        return previous;
    mesh->opaqueIndices.resize(count);
    mesh->opaque.resize(src.size());
    auto used = meshopt_optimizeVertexFetch(mesh->opaque.data(), mesh->opaqueIndices.data(), count,
                                            src.data(), src.size(), sizeof(Vertex));
    mesh->opaque.resize(used);
    mesh->opaque.shrink_to_fit();
    mesh->opaqueIndices.shrink_to_fit();
    mesh->surfaceError =
        previous->surfaceError + error * meshopt_simplifyScale(&src[0].x, src.size(), sizeof(Vertex));
    return mesh;
}
} // namespace

std::vector<MeshScene::Object> buildCreationMeshes(const World &w, uint64_t revision,
                                                   std::vector<MeshScene::Cluster> *clusters,
                                                   const MeshScene *previousScene,
                                                   const QString &onlyPlacement, uint64_t objectBudget) {
    std::vector<MeshScene::Object> result;
    if (!w.generated)
        return result;
    std::vector<std::vector<uint64_t>> keys(w.generated->objects.size());
    std::vector<const MeshScene::Object *> retained(keys.size());
    if (onlyPlacement.isEmpty()) {
        // Retained scatter winners have exactly the same voxel ownership.
        // The old draw list must correspond one-to-one with that pass. Fall
        // back to shape reconstruction for manual edits or skipped scenes.
        const auto &owners = w.generated->replayOwners;
        bool indexed = false;
        if ((!w.heights.partitions || !w.heights.partitions->sparse) &&
            previousScene && previousScene->biomeMarkers==w.biomeMarkers && previousScene->generated && w.creation.presets.empty() &&
            previousScene->creation.presets.empty() && w.overrides.empty() && previousScene->editedCells.empty() &&
            previousScene->assets == w.assets && w.generated->replaySource == previousScene->generated->objectIdentity &&
            previousScene->objects.size() == owners.size() &&
            previousScene->worldArea == QRect(w.originX,w.originZ,w.width,w.depth)) {
            indexed = w.generated->footprintsComplete;
            for (size_t i = 0; i < owners.size(); ++i) {
                const auto &old = previousScene->objects[i];
                if (!old.instanced || !old.shape || owners[i] < 0 || size_t(owners[i]) >= keys.size()) continue;
                const auto &current = w.generated->objects[owners[i]];
                if (old.id == current.id && old.ownerId == current.ownerId && old.placement == current.placement)
                    retained[owners[i]] = &old;
            }
        }
        auto gather = [&](const auto &cells) {
            for (auto [key, owner] : cells)
                if (owner < keys.size() && !retained[owner] && !w.explicitOverride(key))
                    keys[owner].push_back(key);
        };
        if (indexed) {
            // Every winning footprint covers all of that object's cells. A
            // footprint can straddle several pages, so visit their union once.
            std::set<int> pages;
            for (const auto &f : w.generated->scatterFootprints) {
                if (f.owner < 0 || retained[f.owner]) continue;
                const auto &r = f.bounds;
                for (int z = (r.top()-w.originZ)/16; z <= (r.bottom()-w.originZ)/16; ++z)
                    for (int x = (r.left()-w.originX)/16; x <= (r.right()-w.originX)/16; ++x)
                        pages.insert(z*w.chunksX()+x);
            }
            for (int id : pages)
                if (const auto *page = w.generated->objectCells.page(id)) gather(*page);
        } else gather(w.generated->objectCells);
    } else {
        for (int pageId : w.generated->placementPages)
            if (const auto *page = w.generated->objectCells.page(pageId))
                for (const auto &[key, owner] : *page)
                    if (w.generated->objects[owner].id == onlyPlacement && !w.explicitOverride(key))
                        keys[owner].push_back(key);
    }
    if (w.heights.partitions && w.heights.partitions->sparse)
        for (auto &cells : keys)
            std::erase_if(cells, [&](uint64_t key) {
                int x,y,z;
                w.decode(key,x,y,z);
                return !w.visiblePartition(x,z);
            });
    std::unordered_map<int, int> heights;
    size_t meshBytes = 0;
    if (!objectBudget)
        objectBudget = terrainMemoryBudget(physicalMemoryBytes(), 50);
    auto bytes = [](const MeshPtr &mesh) {
        return (mesh->opaque.size() + mesh->transparent.size() + mesh->water.size()) * sizeof(Vertex) +
               mesh->opaqueIndices.size() * sizeof(uint32_t) + mesh->emitters.size() * sizeof(ChunkMesh::Emitter);
    };
    auto account = [&](const MeshPtr &mesh) {
        meshBytes += bytes(mesh);
        if (meshBytes > objectBudget)
            throw std::runtime_error("资产网格超过场景工作内存，请在偏好设置的性能页调整工作内存比例");
    };
    auto sample = [&](int x, int y, int z) -> Block {
        if (!w.contains(x, y, z))
            return Air;
        auto c = w.column(x, z);
        auto [it, added] = heights.try_emplace(c);
        if (added)
            it->second = w.height(x, z);
        return w.blockAtHeight(x, y, z, it->second);
    };
    QHash<QString, std::vector<const MeshScene::Object *>> cached;
    if (previousScene && previousScene->assets == w.assets &&
        previousScene->worldArea == QRect(w.originX, w.originZ, w.width, w.depth))
        for (const auto &object : previousScene->objects)
            if (!object.instanced) cached[object.id].push_back(&object);
    QHash<QString, QString> exemplar;
    for (auto it = cached.cbegin(); it != cached.cend(); ++it) {
        const auto &entry = *it->front();
        if (entry.ownerId == entry.placement.id) exemplar.insert(entry.placement.assetId, entry.id);
    }
    std::map<size_t, const MeshScene::Object *> reused;
    auto translate = [](MeshPtr src, QVector3D offset) -> MeshPtr {
        if (offset.isNull())
            return src;
        auto mesh = std::make_shared<ChunkMesh>(*src);
        for (auto *part : {&mesh->opaque, &mesh->transparent, &mesh->water})
            for (auto &v : *part) {
                v.x += offset.x();
                v.y += offset.y();
                v.z += offset.z();
            }
        for (auto &light : mesh->emitters) light.center += offset;
        mesh->center += offset;
        mesh->lower += offset;
        mesh->upper += offset;
        return mesh;
    };
    // Compare the actual surviving cells, not just the asset ID. Rotations,
    // clipping and per-block edits may leave different shapes of the same asset.
    using Shape = std::vector<std::pair<int64_t, Block>>;
    std::map<QString, std::map<Shape, size_t>> prototypes;
    std::map<size_t, size_t> copies;
    // A retained prototype may follow a new tree in raster order. Index
    // these first to avoid accumulating another GPU buffer on every edit.
    std::map<QString, std::map<Shape, const MeshScene::Object *>> existing;
    std::set<const ChunkMesh *> charged;
    for (const auto *entry : retained)
        if (entry && charged.insert(entry->mesh.get()).second) {
            account(entry->mesh);
            for (const auto &lod : entry->lods) account(lod);
            existing[entry->placement.assetId].emplace(*entry->shape, entry);
        }
    std::vector<size_t> kept;
    result.reserve(keys.size());
    for (size_t i = 0; i < keys.size(); ++i) {
        if (const auto *entry = retained[i]) {
            kept.push_back(result.size());
            result.push_back(*entry);
            continue;
        }
        if (keys[i].empty())
            continue;
        std::sort(keys[i].begin(), keys[i].end());
        const auto &object = w.generated->objects[i];
        const auto root = object.placement.position;
        const int64_t origin =
            (int64_t(qRound(root.y())) * w.depth + qRound(root.z())) * w.width + qRound(root.x());
        auto shape = std::make_shared<std::vector<std::pair<int64_t, Block>>>();
        shape->reserve(keys[i].size());
        bool dependsOnContact = false;
        for (auto key : keys[i]) {
            const Block b = w.generated->cells.at(key);
            shape->emplace_back(int64_t(key) - origin, b);
            dependsOnContact |= b != Water && w.models[b]->translucent;
            if(w.biomeMarkers && (b==Water || std::any_of(w.models[b]->faces.begin(),w.models[b]->faces.end(),
                                                            [](const auto &f){return f.tint!=BiomeTint::None;}))) {
                int x,y,z;
                w.decode(key,x,y,z);
                // Distinguish only the local tint pattern. Identical trees in a
                // single biome still share one mesh and all its detail levels.
                shape->emplace_back(std::numeric_limits<int64_t>::min(),Block(w.markedBiomeAt(x,z)));
            }
        }
        const bool scatter = object.ownerId != object.id;
        if (scatter && !dependsOnContact) {
            const auto &previous = existing[object.placement.assetId];
            if (auto it = previous.find(*shape); it != previous.end()) {
                auto entry = *it->second;
                entry.meshOffset += root - entry.placement.position;
                entry.id = object.id;
                entry.ownerId = object.ownerId;
                entry.placement = object.placement;
                kept.push_back(result.size());
                result.push_back(std::move(entry));
                continue;
            }
            const auto &variants = prototypes[object.placement.assetId];
            if (auto it = variants.find(*shape); it != variants.end()) {
                const auto &source = result[it->second];
                auto entry = source;
                entry.id = object.id;
                entry.ownerId = object.ownerId;
                entry.placement = object.placement;
                entry.meshOffset = QVector3D(qRound(root.x()), qRound(root.y()), qRound(root.z())) -
                    QVector3D(qRound(source.placement.position.x()), qRound(source.placement.position.y()),
                              qRound(source.placement.position.z()));
                copies.emplace(result.size(), it->second);
                result.push_back(std::move(entry));
                continue;
            }
        }
        // All sections share one shape key: a change on either side of a seam
        // invalidates both neighbours, and whole-instance moves can reuse every section.
        auto found = cached.constFind(object.id);
        if (found == cached.cend() && object.ownerId == object.placement.id)
            found = cached.constFind(exemplar.value(object.placement.assetId));
        if (!dependsOnContact && found != cached.cend()) {
            const auto *old = found->front();
            const auto delta = root - old->placement.position;
            if (old->shape && *shape == *old->shape && old->placement.assetId == object.placement.assetId &&
                (old->id == object.id || !delta.isNull()) &&
                delta == QVector3D(qRound(delta.x()), qRound(delta.y()), qRound(delta.z()))) {
                for (const auto *section : *found) {
                    auto entry = *section;
                    entry.id = object.id;
                    entry.ownerId = object.ownerId;
                    entry.placement = object.placement;
                    entry.mesh = translate(entry.mesh, delta);
                    account(entry.mesh);
                    entry.lods.resize(1);
                    entry.lods.front() = translate(entry.lods.front(), delta);
                    account(entry.lods.front());
                    reused.emplace(result.size(), section);
                    result.push_back(std::move(entry));
                }
                continue;
            }
        }
        VoxelLights lights;
        int x0 = w.width + w.originX, z0 = w.depth + w.originZ;
        int x1 = w.originX, z1 = w.originZ;
        for (auto key : keys[i]) {
            int x, y, z;
            w.decode(key, x, y, z);
            lights.add(w,x,y,z,w.generated->cells.at(key));
            x0 = std::min(x0, x);
            x1 = std::max(x1, x);
            z0 = std::min(z0, z);
            z1 = std::max(z1, z);
        }
        const bool tiled = x1 - x0 >= 64 || z1 - z0 >= 64;
        std::map<std::pair<int, int>, std::vector<uint64_t>> sections;
        if (tiled) {
            for (auto key : keys[i]) {
                int x, y, z;
                w.decode(key, x, y, z);
                sections[{(x - x0) / 32, (z - z0) / 32}].push_back(key);
            }
        } else {
            sections[{0, 0}] = std::move(keys[i]);
        }
        size_t originalBytes = 0;
        for (const auto &[section, cells] : sections) {
            auto mesh = std::make_shared<ChunkMesh>();
            mesh->revision = revision;
            HazeBins haze;
            for (auto key : cells) {
                int x, y, z;
                w.decode(key, x, y, z);
                const auto block = sample(x, y, z);
                auto ownNeighbor = [&](int nx, int ny, int nz) -> Block {
                    if (!w.contains(nx, ny, nz) || !w.visiblePartition(nx,nz))
                        return Air;
                    const auto neighborKey = w.key(nx, ny, nz);
                    const auto owner = w.generated->objectCells.get(neighborKey);
                    if (owner && *owner == i && !w.explicitOverride(neighborKey)) return sample(nx, ny, nz);
                    // Suppress coincident translucent boundaries at an object
                    // seam. The committed terrain retains its solid backing.
                    if (block != Water && w.models[block]->translucent)
                        return w.block(nx, ny, nz);
                    return Air;
                };
                // Complete exterior faces remain available while a cached object
                // moves away from terrain or another object. Depth testing hides
                // the contact faces in the committed scene.
                cellMesh(w, *mesh, x, y, z, block, ownNeighbor, &haze);
            }
            haze.finish(*mesh);
            lights.illuminate(w, *mesh, [&](int x, int y, int z) -> Block {
                if(!w.contains(x,y,z))
                    return Air;
                const auto k=w.key(x,y,z);
                const auto owner=w.generated->objectCells.get(k);
                return owner && *owner==i && !w.explicitOverride(k) ? sample(x,y,z) : Air;
            });
            if (mesh->opaque.empty() && mesh->transparent.empty() && mesh->water.empty())
                continue;
            bounds(*mesh);
            originalBytes += bytes(mesh);
            if (originalBytes > 128ull * 1024 * 1024)
                throw std::runtime_error("单资产显示网格超过128MiB预算");
            account(mesh);
            MeshScene::Object entry{object.id, object.ownerId, object.placement, mesh, {}, shape};
            if (scatter && !dependsOnContact && !tiled && mesh->transparent.empty() && mesh->water.empty()) {
                entry.instanced = true;
                prototypes[object.placement.assetId].emplace(*shape, result.size());
            }
            auto first = simplify(w, mesh, .28f, .027f);
            account(first);
            entry.lods.push_back(std::move(first));
            result.push_back(std::move(entry));
        }
    }
    // Reserve the original mesh and first distant mesh for every object before
    // spending the remaining preview budget on optional finer LOD transitions.
    constexpr std::array<float, 5> ratios{.28f, .14f, .07f, .032f, .012f};
    constexpr std::array<float, 5> tolerances{.027f, .05f, .10f, .20f, .42f};
    auto nextKept = kept.begin();
    for (size_t i = 0; i < result.size(); ++i) {
        if (nextKept != kept.end() && *nextKept == i) {
            ++nextKept;
            continue;
        }
        auto &entry = result[i];
        if (auto copy = copies.find(i); copy != copies.end()) {
            entry.lods = result[copy->second].lods;
            continue;
        }
        if (auto found = reused.find(i); found != reused.end()) {
            const auto &old = *found->second;
            const auto delta = entry.placement.position - old.placement.position;
            for (size_t level = 1; level < old.lods.size(); ++level) {
                if (bytes(old.lods[level]) > objectBudget - meshBytes)
                    continue;
                auto lod = translate(old.lods[level], delta);
                account(lod);
                entry.lods.push_back(std::move(lod));
            }
            continue;
        }
        size_t previousLevel = 0;
        for (size_t level = 1; level < ratios.size(); ++level) {
            const auto &previous = entry.lods.back();
            auto lod = entry.mesh->transparent.empty() && entry.mesh->water.empty()
                           ? nextLevel(previous, ratios[level] / ratios[previousLevel], tolerances[level])
                           : simplify(w, entry.mesh, ratios[level], tolerances[level]);
            if (lod == previous || bytes(lod) >= bytes(previous))
                continue;
            if (bytes(lod) > objectBudget - meshBytes)
                continue;
            account(lod);
            entry.lods.push_back(std::move(lod));
            previousLevel = level;
        }
    }
    if (clusters) {
        // One far draw per occupied cell of a PCG volume. Do not merge
        // independently selectable placements or transparent sorting domains.
        std::map<std::tuple<QString, int, int>, std::vector<size_t>> groups;
        for (size_t i = 0; i < result.size(); ++i) {
            const auto &o = result[i];
            if (o.instanced || o.id == o.ownerId || o.lods.empty() || !o.mesh->transparent.empty() || !o.mesh->water.empty())
                continue;
            groups[{o.ownerId, int(std::floor(o.mesh->center.x() / 64)),
                    int(std::floor(o.mesh->center.z() / 64))}]
                .push_back(i);
        }
        for (auto &[key, members] : groups) {
            if (members.size() < 2)
                continue;
            // Prefer the cheapest acceptable level at draw time. The middle
            // band also batches forests whose outer silhouette is still visible.
            for (size_t level : {size_t(4), size_t(1)}) {
                size_t batchBytes = 0;
                for (auto i : members) {
                    const auto &levels = result[i].lods;
                    batchBytes += bytes(levels[std::min(level, levels.size() - 1)]);
                }
                if (batchBytes > objectBudget - meshBytes)
                    continue;
                auto batch = std::make_shared<ChunkMesh>();
                batch->revision = revision;
                batch->lower = result[members.front()].mesh->lower;
                batch->upper = result[members.front()].mesh->upper;
                for (auto i : members) {
                    const auto &o = result[i];
                    auto &src = *o.lods[std::min(level, o.lods.size() - 1)];
                    uint32_t offset = uint32_t(batch->opaque.size());
                    batch->emitters.insert(batch->emitters.end(),src.emitters.begin(),src.emitters.end());
                    batch->opaque.insert(batch->opaque.end(), src.opaque.begin(), src.opaque.end());
                    for (auto idx : src.opaqueIndices)
                        batch->opaqueIndices.push_back(offset + idx);
                    for (int axis = 0; axis < 3; ++axis) {
                        batch->lower[axis] = std::min(batch->lower[axis], o.mesh->lower[axis]);
                        batch->upper[axis] = std::max(batch->upper[axis], o.mesh->upper[axis]);
                    }
                    batch->surfaceError = std::max(batch->surfaceError, src.surfaceError);
                }
                batch->center = (batch->lower + batch->upper) * .5f;
                account(batch);
                clusters->push_back({batch, members});
            }
        }
    }
    return result;
}
MeshPtr surfaceStudy(const World &w,int cap,bool continuous,const std::atomic_bool &cancel) {
    auto mesh=std::make_shared<ChunkMesh>();
    // A bounded, world-aligned height mesh uses the live camera and normal renderer.
    const int stride=std::max(1,(std::max(w.width,w.depth)-1+cap-2)/(cap-1));
    const int nx=(w.width-1+stride-1)/stride+1,nz=(w.depth-1+stride-1)/stride+1;
    auto &vertices=mesh->opaque;
    vertices.reserve(size_t(nx)*nz);
    mesh->opaqueIndices.reserve(size_t(nx-1)*(nz-1)*6);
    QHash<int,QRgb> swatches;
    std::vector<bool> present(size_t(nx)*nz);
    for(int j=0;j<nz;++j) {
        if(cancel.load())return {};
        int z=w.originZ+std::min(w.depth-1,j*stride);
        for(int i=0;i<nx;++i) {
            int x=w.originX+std::min(w.width-1,i*stride);
            auto index=uint32_t(vertices.size());
            present[index]=w.hasPartition(x,z);
            int y=present[index]?w.height(x,z):0;
            QRgb c=present[index]?columnTone(w,x,z,y,continuous,swatches):0;
            vertices.push_back({x+.5f,y+1.f,z+.5f,0,1,0,qRed(c)/255.f,qGreen(c)/255.f,qBlue(c)/255.f,1,-1,-1});
            if(!i || !j || !present[index] || !present[index-1] || !present[index-nx] || !present[index-nx-1])continue;
            uint32_t a=index-nx-1,b=index-1;
            mesh->opaqueIndices.insert(mesh->opaqueIndices.end(),{a,b,a+1,a+1,b,b+1});
        }
    }
    for(int j=0;j<nz;++j) {
        if(cancel.load())return {};
        for(int i=0;i<nx;++i) {
            const int k=j*nx+i;
            auto pos=[&](int t){const auto &v=vertices[present[t]?t:k];return QVector3D(v.x,v.y,v.z);};
            auto normal=QVector3D::normal(pos(j+1<nz?k+nx:k)-pos(j?k-nx:k),
                                          pos(i+1<nx?k+1:k)-pos(i?k-1:k));
            auto &v=vertices[k];
            if(normal.y()>0) {v.nx=normal.x();v.ny=normal.y();v.nz=normal.z();}
        }
    }
    if(mesh->opaqueIndices.empty())vertices.clear();
    if(!vertices.empty())bounds(*mesh);
    return mesh;
}
MeshPtr buildTerrainAssetPreview(const TerrainInstance &terrain, int maxSamples) {
    auto mesh = std::make_shared<ChunkMesh>();
    const auto &image = *terrain.image;
    const int nx = std::clamp(image.width, 2, maxSamples), nz = std::clamp(image.depth, 2, maxSamples);
    const float sx = std::max(1, terrain.width - 1) * terrain.scaleX * .01f;
    const float sy = (terrain.high - terrain.low) * terrain.scaleY * .01f;
    const float sz = std::max(1, terrain.depth - 1) * terrain.scaleZ * .01f;
    QMatrix4x4 pose;
    pose.scale(64.f / std::max({sx, sy, sz}));
    pose.rotate(terrain.rotationY, 0, 1, 0);
    pose.rotate(terrain.rotationX, 1, 0, 0);
    pose.rotate(terrain.rotationZ, 0, 0, 1);
    std::vector<QVector3D> points;
    std::vector<float> elevations;
    for (int z = 0; z < nz; ++z)
        for (int x = 0; x < nx; ++x) {
            float u = float(x) / (nx - 1), v = float(z) / (nz - 1);
            const float height=float(image.sample(u,v));
            elevations.push_back(terrain.inverted?1-height:height);
            points.push_back(pose.map(QVector3D((u-.5f)*sx,(elevations.back()-.5f)*sy,(v-.5f)*sz)));
        }
    for (int z = 0; z < nz; ++z)
        for (int x = 0; x < nx; ++x) {
            int i = z * nx + x;
            auto dx = points[z * nx + std::min(nx - 1, x + 1)] - points[z * nx + std::max(0, x - 1)];
            auto dz = points[std::min(nz - 1, z + 1) * nx + x] - points[std::max(0, z - 1) * nx + x];
            auto n = QVector3D::crossProduct(dz, dx).normalized(), p = points[i];
            static const QVector3D ramp[]={{.12f,.32f,.33f},{.24f,.49f,.30f},{.54f,.64f,.34f},
                {.69f,.61f,.40f},{.49f,.44f,.40f},{.66f,.67f,.70f},{.96f,.98f,1.f}};
            const float level=std::clamp(elevations[i],0.f,1.f)*6;
            const int j=std::min(5,int(level));
            auto color=ramp[j]+(ramp[j+1]-ramp[j])*(level-j);
            if(terrain.hasAlbedo()) {
                const float u=float(x)/(nx-1),v=float(z)/(nz-1);
                for(int c=0;c<3;++c)color[c]=float(terrain.material[6+c]->sample(u,v));
            }
            if(terrain.previewMode) {
                const float u=float(x)/(nx-1),v=float(z)/(nz-1);
                const float f=terrain.previewField?float(terrain.previewField->sample(u,v)):0;
                QVector3D ink(f,f,f);
                if(terrain.previewMode==2)
                    ink=QVector3D(std::clamp(2*f-.5f,0.f,1.f),1-std::abs(2*f-1),std::clamp(1.5f-2*f,0.f,1.f));
                if(terrain.previewMode==3)ink=.5f*(n+QVector3D(1,1,1));
                if(terrain.previewMode==4) {
                    float dark=0;
                    for(int k:{1,3,7}) {
                        float d=(elevations[z*nx+std::min(nx-1,x+k)]+elevations[z*nx+std::max(0,x-k)]+
                            elevations[std::min(nz-1,z+k)*nx+x]+elevations[std::max(0,z-k)*nx+x])*.25f-elevations[i];
                        dark+=std::clamp(d*nx/k,0.f,1.f)/3;
                    }
                    ink=QVector3D(1,1,1)*(1-dark);
                }
                if(terrain.previewMode==5)ink=QVector3D(.06f,.33f,.84f)*f+color*(1-f);
                color+=(ink-color)*(terrain.previewOpacity*.01f);
            }
            mesh->opaque.push_back(
                {p.x(), p.y(), p.z(), n.x(), n.y(), n.z(), color.x(),color.y(),color.z(),1.f,-1.f,-1.f});
            if (x + 1 < nx && z + 1 < nz) {
                uint32_t a = i, b = i + nx;
                mesh->opaqueIndices.insert(mesh->opaqueIndices.end(), {a, b, a + 1, a + 1, b, b + 1});
            }
        }
    bounds(*mesh);
    return mesh;
}
World assetPreviewWorld(const World &source) {
    World result;
    result.assets = source.assets;
    result.palette = source.palette;
    result.models = source.models;
    return result;
}
MeshPtr buildAssetGhost(World w, const StructureAsset &asset, const PreviewTints &tints, QVector3D translation) {
    auto key = [](int x, int y, int z) {
        return (uint64_t(uint16_t(x)) << 32) | (uint64_t(uint16_t(y)) << 16) | uint16_t(z);
    };
    // Dense local coordinates avoid a hash lookup for every face on solid
    // shapes. Sparse, oversized and out-of-bounds removal previews use keys.
    const int nx = asset.width, ny = asset.height, nz = asset.depth;
    const auto inside = [=](int x, int y, int z) {
        return x >= 0 && x < nx && y >= 0 && y < ny && z >= 0 && z < nz;
    };
    const bool dense = nx > 0 && nx <= 512 && ny > 0 && ny <= 384 && nz > 0 && nz <= 512 &&
                       size_t(nx) * ny * nz <= asset.blocks.size() * 8 &&
                       std::all_of(asset.blocks.begin(), asset.blocks.end(),
                                   [&](const auto &b) { return inside(b.x, b.y, b.z); });
    const auto index = [=](int x, int y, int z) { return (x * ny + y) * nz + z; };
    std::vector<Block> cells;
    std::unordered_map<uint64_t, Block> blocks;
    if (dense)
        cells.resize(nx * ny * nz, Air);
    else
        blocks.reserve(asset.blocks.size());
    QHash<QString, Block> palette;
    VoxelLights lights;
    for (const auto &b : asset.blocks) {
        auto it = palette.constFind(b.state);
        if (it == palette.cend()) {
            BlockState state;
            QString error;
            it = palette.insert(b.state, parseCreationBlock(b.state, state, error) ? w.intern(state) : Air);
        }
        lights.add(w,b.x,b.y,b.z,*it);
        if (dense)
            cells[index(b.x, b.y, b.z)] = *it;
        else
            blocks[key(b.x, b.y, b.z)] = *it;
    }
    auto sample = [&](int x, int y, int z) {
        if (dense)
            return inside(x, y, z) ? cells[index(x, y, z)] : Air;
        auto it = blocks.find(key(x, y, z));
        return it == blocks.end() ? Air : it->second;
    };
    auto mesh = std::make_shared<ChunkMesh>();
    HazeBins haze;
    for (const auto &b : asset.blocks) {
        if (tints.empty()) {
            cellMesh(w, *mesh, b.x, b.y, b.z, sample(b.x, b.y, b.z), sample, &haze);
            continue;
        }
        auto opaque = mesh->opaque.size(), transparent = mesh->transparent.size(), water = mesh->water.size();
        auto tint = tints.find({b.x, b.y, b.z});
        // Unchanged geometry remains visible through the translucent changed cells.
        auto previewSample = [&](int x, int y, int z) {
            return tint == tints.end() && tints.contains({x, y, z}) ? Air : sample(x, y, z);
        };
        cellMesh(w, *mesh, b.x, b.y, b.z, sample(b.x, b.y, b.z), previewSample, tint == tints.end() ? &haze : nullptr);
        if (tint != tints.end()) {
            auto color = [&](auto &vertices, size_t begin) {
                for (size_t i = begin; i < vertices.size(); ++i) {
                    auto &v = vertices[i];
                    v.r = tint->second.x();
                    v.g = tint->second.y();
                    v.b = tint->second.z();
                    v.a = .35f;
                    v.u = v.v = -1;
                }
            };
            color(mesh->opaque, opaque);
            color(mesh->transparent, transparent);
            color(mesh->water, water);
            // Alpha values only blend in the transparent pass; never leave tinted
            // solids in the depth-writing opaque pass or the water shader.
            mesh->transparent.insert(mesh->transparent.end(), mesh->opaque.begin() + opaque,
                                     mesh->opaque.end());
            mesh->transparent.insert(mesh->transparent.end(), mesh->water.begin() + water, mesh->water.end());
            mesh->opaque.resize(opaque);
            mesh->water.resize(water);
        }
    }
    haze.finish(*mesh);
    lights.illuminate(w, *mesh, sample);
    // Bake the inspector's world coordinates before publishing the immutable
    // mesh. Lighting above still samples the asset's local voxel grid.
    if (!translation.isNull()) {
        for (auto *vertices : {&mesh->opaque, &mesh->transparent, &mesh->water})
            for (auto &vertex : *vertices) {
                vertex.x += translation.x();
                vertex.y += translation.y();
                vertex.z += translation.z();
            }
        for (auto &emitter : mesh->emitters)
            emitter.center += translation;
    }
    bounds(*mesh);
    return mesh;
}

// One cache per active stroke, touched only by its serial preview worker.
// A one-cell halo dirties the neighbouring tile when a boundary face changes.
struct SculptMeshCache {
    using Key = std::tuple<int, int, int>;
    struct Tile {
        std::unordered_map<int, Block> cells;
        MeshPtr mesh;
    };
    std::map<Key, Tile> tiles;
    VoxelLights lights;
    QHash<QString, Block> palette;
    std::map<Key, QString> previous;
    std::map<Key, Block> original;
    std::optional<World> world;
    int clip = 384;
    static int div16(int n) { return n < 0 ? (n - 15) / 16 : n / 16; }
    static Key tile(int x, int y, int z) { return {div16(x), div16(y), div16(z)}; }
    static int slot(int x, int y, int z) { return (x & 15) * 256 + (y & 15) * 16 + (z & 15); }
    Block parse(const QString &s) {
        if (s.isEmpty())
            return Air;
        auto found = palette.constFind(s);
        if (found != palette.cend())
            return *found;
        BlockState state;
        QString error;
        if (!world) throw std::logic_error("雕刻预览缺少材质库");
        auto id = parseCreationBlock(s, state, error) ? world->intern(state) : Air;
        palette.insert(s, id);
        return id;
    }
    Block at(int x, int y, int z) const {
        auto t = tiles.find(tile(x, y, z));
        if (t == tiles.end())
            return Air;
        auto c = t->second.cells.find(slot(x, y, z));
        return c == t->second.cells.end() ? Air : c->second;
    }
};
std::shared_ptr<SculptMeshCache> makeSculptCache() {
    return std::make_shared<SculptMeshCache>();
}

std::vector<MeshPtr> sculptMeshes(SculptMeshCache &c, World &world, const StructureAsset &asset,
                                  const std::map<std::tuple<int, int, int>, QString> &changes, int clip) {
    using Key = SculptMeshCache::Key;
    std::set<Key> dirty;
    if (!c.world || c.clip != clip) {
        c = {};
        c.world.emplace(std::move(world));
        c.clip = clip;
        for (const auto &b : asset.blocks) {
            int x = b.x + qRound(asset.modelOrigin.x()), y = b.y + qRound(asset.modelOrigin.y()),
                z = b.z + qRound(asset.modelOrigin.z());
            if (y >= clip)
                continue;
            auto k = c.tile(x, y, z);
            const auto block = c.parse(b.state);
            c.tiles[k].cells[c.slot(x, y, z)] = block;
            c.lights.add(*c.world, x, y, z, block);
        }
        for (const auto &[k, t] : c.tiles)
            dirty.insert(k);
    }
    std::set<Key> relight;
    auto put = [&](Key k, Block b) {
        auto [x, y, z] = k;
        if (y >= clip)
            return;
        auto key = c.tile(x, y, z);
        auto &t = c.tiles[key];
        const auto previous = c.at(x, y, z);
        if (c.world->models[previous]->emission > 0) {
            auto bucket = c.lights.buckets.find(VoxelLights::key(x, y, z));
            if (bucket != c.lights.buckets.end()) {
                std::erase_if(bucket->second,
                              [&](const auto &s) { return s.x == x && s.y == y && s.z == z; });
                if (bucket->second.empty())
                    c.lights.buckets.erase(bucket);
            }
        }
        c.lights.add(*c.world, x, y, z, b);
        if (!c.lights.buckets.empty() || c.world->models[previous]->emission > 0)
            relight.insert(key);
        if (b == Air)
            t.cells.erase(c.slot(x, y, z));
        else
            t.cells[c.slot(x, y, z)] = b;
        dirty.insert(key);
        for (auto &n : normals)
            dirty.insert(c.tile(x + n[0], y + n[1], z + n[2]));
    };
    for (const auto &[k, s] : c.previous)
        if (!changes.contains(k)) {
            put(k, c.original.at(k));
            c.original.erase(k);
        }
    for (const auto &[k, s] : changes) {
        auto old = c.previous.find(k);
        if (old != c.previous.end() && old->second == s)
            continue;
        auto [x, y, z] = k;
        if (old == c.previous.end())
            c.original.emplace(k, c.at(x, y, z));
        put(k, c.parse(s));
    }
    c.previous = changes;
    // A changed lamp or occluder can affect distant receivers, including
    // when the last light was removed. Expand only once per edited tile.
    constexpr int radius = (World::LavaReach + 15) / 16;
    for (const auto &[x, y, z] : relight)
        for (int i = x - radius; i <= x + radius; ++i)
            for (int j = y - radius; j <= y + radius; ++j)
                for (int k = z - radius; k <= z + radius; ++k)
                    if (c.tiles.contains({i, j, k}))
                        dirty.insert({i, j, k});
    for (auto k : dirty) {
        auto it = c.tiles.find(k);
        if (it == c.tiles.end())
            continue;
        auto &t = it->second;
        auto [tx, ty, tz] = k;
        auto mesh = std::make_shared<ChunkMesh>();
        auto sample = [&](int x, int y, int z) {
            if (c.tile(x, y, z) != k)
                return c.at(x, y, z);
            auto p = t.cells.find(c.slot(x, y, z));
            return p == t.cells.end() ? Air : p->second;
        };
        HazeBins haze;
        for (auto [i, b] : t.cells)
            cellMesh(*c.world, *mesh, tx * 16 + i / 256, ty * 16 + (i / 16) % 16, tz * 16 + i % 16, b,
                     sample, &haze);
        haze.finish(*mesh);
        c.lights.illuminate(*c.world, *mesh, sample);
        bounds(*mesh);
        t.mesh = std::move(mesh);
    }
    std::vector<MeshPtr> meshes;
    size_t bytes = 0;
    for (const auto &[k, t] : c.tiles) {
        if (!t.mesh)
            continue;
        auto &m = *t.mesh;
        auto count = m.opaque.size() + m.transparent.size() + m.water.size();
        if (!count)
            continue;
        bytes += count * sizeof(Vertex) + m.emitters.size() * sizeof(ChunkMesh::Emitter);
        if (bytes > 128ull * 1024 * 1024)
            throw std::runtime_error("雕刻预览超过128MiB预算");
        meshes.push_back(t.mesh);
    }
    // A completely carved asset still has to hide the old inspector geometry.
    if (meshes.empty())
        meshes.push_back(std::make_shared<ChunkMesh>());
    return meshes;
}
} // namespace wb
