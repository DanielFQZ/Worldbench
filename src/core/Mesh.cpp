#include "Mesh.h"
#include "LiquidSurface.h"
#include "BlockLight.h"
#include "RenderSupport.h"
#include <algorithm>
#include <bit>
#include <bitset>
#include <unordered_map>
#include <cmath>
#include <limits>
namespace wb {
std::set<int> editedTerrainChunks(const World &w, std::set<int> *overlays) {
    if (overlays) overlays->clear();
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
                // Paths and farmland are 15/16 high. Resolve the missing sixteenth
                // only in near chunks, exactly like the surrounding voxel steps.
                const auto &name = w.palette[actual].name;
                const bool shallowSoil = y == height && !w.models[actual]->translucent &&
                    (name == "minecraft:dirt_path" || name == "minecraft:farmland" ||
                     name == "minecraft:grass_path");
                if (actual == natural || ((opaqueCube(actual) || shallowSoil) && opaqueCube(natural)))
                    continue;
                // Added blocks above dry land can be drawn over continuous ground.
                // A cut or underwater modification still needs a complete patch.
                if (overlays && natural == Air && actual != Water && block == actual) {
                    overlays->insert(id);
                    continue;
                }
                ids.insert(id);
                // A changed boundary voxel can expose a face in its neighbour.
                for (const auto &offset : {QPoint(-1, 0), QPoint(1, 0), QPoint(0, -1), QPoint(0, 1)}) {
                    const int nx = x + offset.x(), nz = z + offset.y();
                    if (w.contains(nx, y, nz))
                        ids.insert((nz - w.originZ) / 16 * w.chunksX() + (nx - w.originX) / 16);
                }
            }
        }
    if (overlays)
        for (int id : ids) overlays->erase(id);
    return ids;
}
namespace {
// The face receiver is the centre of the cell directly outside the surface.
// March between voxel centres, testing every crossed boundary. Tied crossings
// include both side neighbours so touching solids don't leak at diagonal seams.
struct VoxelVolume {
    using Key = VoxelLights::Key;
    static constexpr int reach = World::LavaReach, side = VoxelLights::tile + 2 * reach;
    const World &world;
    const std::function<Block(int, int, int)> &sample;
    Key origin;
    std::vector<Block> cells;
    std::map<Block, QVector3D> reflectance;

    Block solid(Key p) {
        const int x = p[0] - origin[0], y = p[1] - origin[1], z = p[2] - origin[2];
        if (unsigned(x) >= side || unsigned(y) >= side || unsigned(z) >= side)
            return Air;
        auto &b = cells[x + side * (z + side * y)];
        if (b == std::numeric_limits<Block>::max()) {
            b = sample(p[0], p[1], p[2]);
            if (b != Air && (!world.models[b]->full || world.models[b]->translucent || world.isAir(b)))
                b = Air;
        }
        return b;
    }
    struct Hit {
        Key outside, normal;
        Block block = Air;
    };
    Hit trace(Key p, Key delta, bool toLamp) {
        Key steps{}, sign{}, span{};
        int left = 0;
        for (int i = 0; i < 3; ++i) {
            sign[i] = delta[i] > 0 ? 1 : -1;
            span[i] = std::abs(delta[i]);
            left += span[i];
        }
        // The target emitter itself may be opaque.
        while (left > int(toLamp)) {
            int axis = -1;
            for (int i = 0; i < 3; ++i)
                if (steps[i] < span[i] &&
                    (axis < 0 || (2 * steps[i] + 1) * span[axis] < (2 * steps[axis] + 1) * span[i]))
                    axis = i;
            // At a corner reject the ray if any touched side voxel is
            // opaque, including the fourth side when three boundaries tie.
            int tied = 0;
            for (int i = axis + 1; i < 3; ++i)
                if (steps[i] < span[i] &&
                    (2 * steps[i] + 1) * span[axis] == (2 * steps[axis] + 1) * span[i]) {
                    Key q = p;
                    q[i] += sign[i];
                    if (const auto b = solid(q); b != Air)
                        return {p, {}, b};
                    tied |= 1 << i;
                }
            if (tied == 6) {
                const auto b = solid({p[0], p[1] + sign[1], p[2] + sign[2]});
                if (b != Air)
                    return {p, {}, b};
            }
            Key q = p;
            q[axis] += sign[axis];
            if (const auto b = solid(q); b != Air) {
                Key n{};
                n[axis] = -sign[axis];
                return {p, n, b};
            }
            p = q;
            ++steps[axis];
            --left;
        }
        return {};
    }
    // Sample a finite emitter in a local fixed-point grid. The ray starts
    // in the free cell and ends inside the source. At a corner, every
    // incident side must be open, just as for the centre ray.
    bool openTo(Key p, Key d, int axis, int a, int b) {
        Key next{4,4,4}, span{8*d[0],8*d[1],8*d[2]}, step{};
        span[(axis+1)%3] += a;
        span[(axis+2)%3] += b;
        int remaining = 0;
        for (int j=0; j<3; ++j) {
            step[j] = span[j] > 0 ? 1 : -1;
            span[j] = std::abs(span[j]);
            remaining += std::abs(d[j]);
        }
        while (remaining > 1) {
            int first = -1;
            for (int j=0; j<3; ++j)
                if (next[j] < span[j] && (first < 0 || next[j]*span[first] < next[first]*span[j]))
                    first=j;
            if (first<0) return false;
            int mask = 1<<first;
            for (int j=first+1; j<3; ++j)
                if (next[j]<span[j] && next[j]*span[first]==next[first]*span[j]) mask |= 1<<j;
            // Check all nonempty subsets of the simultaneous crossing.
            for (int bits=mask; bits; bits=(bits-1)&mask) {
                if (bits==mask && remaining==std::popcount(unsigned(mask))) continue;
                auto q=p;
                for (int j=0;j<3;++j)
                    if (bits & (1<<j)) q[j]+=step[j];
                if (solid(q)!=Air) return false;
            }
            for (int j=0; j<3; ++j)
                if (mask & (1<<j)) {
                    next[j]+=8;
                    p[j]+=step[j];
                    --remaining;
                }
        }
        return true;
    }
    float visibility(Key p, Key d, bool area) {
        const bool center = trace(p,d,true).block == Air;
        if (!area) return float(center);
        int axis = 0;
        for (int i=1;i<3;++i)
            if (std::abs(d[i]) > std::abs(d[axis])) axis=i;
        if (std::abs(d[axis]) < 2) return float(center);
        int lit = int(center);
        for (int a : {-3,3})
            for (int b : {-3,3})
                lit += openTo(p,d,axis,a,b);
        return float(lit)*.2f;
    }
    QVector3D albedo(Block b) {
        auto [it, added] = reflectance.try_emplace(b);
        if (added) {
            const auto c = surfaceColor(world, b).toVector3D();
            it->second = c * .72f + QVector3D(.12f, .12f, .12f);
        }
        return it->second;
    }
};

// Bound direct lighting even when a lava lake contains thousands of emitters.
// Share a shortlist between adjacent receivers. Fixed world cells and explicit
// tie breaks keep the result stable across chunk boundaries and edit order.
struct ReceiverLights {
    using Key = VoxelLights::Key;
    using Source = VoxelLights::Source;
    static constexpr size_t limit = 16;
    struct Candidate {
        const Source *source;
        int score;
        bool operator<(const Candidate &b) const {
            if (score != b.score)
                return score < b.score;
            return std::tie(source->x, source->y, source->z) <
                   std::tie(b.source->x, b.source->y, b.source->z);
        }
    };
    std::array<Candidate, limit> nearest;
    size_t count = 0;

    void add(const Source &s, Key center) {
        const int dx = s.x - center[0], dy = s.y - center[1], dz = s.z - center[2];
        const int d2 = dx * dx + dy * dy + dz * dz;
        const int r = s.lamp.level + 1;
        // A 3^3 receiver group has a maximum displacement of sqrt(3).
        // The mandatory one-cell offset leaves less than one extra cell.
        if (d2 > r * r ||
            (count == limit && d2 * 1024 > nearest[0].score * World::LavaReach * World::LavaReach))
            return;
        const Candidate item{&s, (d2 + 1) * 1024 / (s.lamp.level * s.lamp.level)};
        if (count == limit) {
            if (!(item < nearest[0]))
                return;
            std::pop_heap(nearest.begin(), nearest.end());
            --count;
        }
        nearest[count++] = item;
        std::push_heap(nearest.begin(), nearest.begin() + count);
    }
    QVector3D direct(VoxelVolume &volume, Key p, Key n, float travelled, bool area = false) const {
        QVector3D total;
        float molten = 0;
        constexpr float reach = float(World::LavaReach);
        const bool touchingLamp = volume.solid(p) != Air;
        for (size_t i = 0; i < count; ++i) {
            const auto &s = *nearest[i].source;
            Key d{s.x - p[0], s.y - p[1], s.z - p[2]};
            int front = d[0] * n[0] + d[1] * n[1] + d[2] * n[2];
            if (front < -1)
                continue;
            // A flush-mounted lamp radiates from its exposed face. Trace the
            // grazing leg through free space, never through the wall behind it.
            const bool flush = front == -1;
            if (flush) {
                if (volume.solid({s.x+n[0],s.y+n[1],s.z+n[2]}) != Air)
                    continue;
                for (int k=0; k<3; ++k) d[k]+=n[k];
                front=0;
            }
            const int d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
            if (touchingLamp && d2)
                continue;
            const float distance = std::sqrt(float(d2));
            // A level-one source still illuminates its immediate contact.
            const float relative = (distance + travelled + (s.lamp.level==1 ? .5f : 1.f)) / s.lamp.level;
            if (relative >= 1)
                continue;
            const float fade = (1.f - relative * relative) * (s.lamp.level / reach);
            const float angle = .58f + .42f * ((front + .5f) / (distance + .5f));
            const float strength = (flush ? .65f : 1.7f) * angle * fade * fade / (1.f + .013f * d2);
            // A continuous lava sheet is one emitter. Counting every solid
            // voxel makes the bank brighter as more of the lake comes into view.
            if (s.lamp.hue == 0 && strength <= molten)
                continue;
            // Dense fields still get the area term for their closest lights.
            const float coverage = volume.visibility(p, d, area && i < 4);
            if (!coverage) continue;
            if (s.lamp.hue == 0)
                molten = std::max(molten, strength * coverage);
            else
                total += s.lamp.color() * (strength * coverage);
        }
        if (molten > 0)
            total += BlockLight{}.color() * (1.6f * molten);
        // Compress the combined energy once, preserving the mixed hue.
        const float peak = std::max({total.x(), total.y(), total.z()});
        return total / (1.f + .9f * peak);
    }
    float material(VoxelVolume &volume, Key p, int axis, int sign, VoxelLights::Pass pass) const {
        if (!count)
            return 1.f;
        const auto occupant = volume.solid(p);
        if (occupant != Air && volume.world.models[occupant]->emission <= 0)
            return 1.f;
        Key n{};
        n[axis] = sign;
        auto energy = direct(volume, p, n, 0, pass == VoxelLights::Pass::Full);
        // Cover the hemisphere including grazing rays to nearby risers and
        // the undersides of lamp supports. Only the first diffuse surface
        // contributes, and its own shadow ray must also reach a lamp. Charge
        // both legs to one reach budget so edit invalidation stays local.
        constexpr int rays[][3] = {{8, 0, 0}, {5, 7, 0},  {5, -7, 0}, {5, 0, 7},  {5, 0, -7},
                                   {6, 5, 4}, {6, -5, 4}, {6, 5, -4}, {6, -5, -4},
                                   {2, 8, 2}, {2, 8, -2}, {2, -8, 2}, {2, -8, -2},
                                   {2, 2, 8}, {2, -2, 8}, {2, 2, -8}, {2, -2, -8}};
        if (occupant == Air && pass == VoxelLights::Pass::Full) {
            // Bound the work in lava fields and dense lamp arrays.
            const int samples = count > 8 ? 9 : int(std::size(rays));
            for (int j = 0; j < samples; ++j) {
                const auto &ray = rays[j];
                Key d;
                d[axis] = ray[0] * sign;
                d[(axis + 1) % 3] = ray[1];
                d[(axis + 2) % 3] = ray[2];
                const auto hit = volume.trace(p, d, false);
                if (hit.block == Air || hit.normal == Key{} || volume.world.models[hit.block]->emission > 0)
                    continue;
                const int x = p[0] - hit.outside[0], y = p[1] - hit.outside[1], z = p[2] - hit.outside[2];
                const float dist = std::sqrt(float(x * x + y * y + z * z)) + .5f;
                auto incident = direct(volume, hit.outside, hit.normal, dist);
                if (!incident.isNull())
                    energy += incident * volume.albedo(hit.block) * (1.35f / samples);
            }
        }
        const float peak = std::max({energy.x(), energy.y(), energy.z()});
        const float shoulder = std::max(0.f, peak - .72f);
        const float scale = shoulder > 0 ? (.72f + shoulder / (1.f + shoulder / .28f)) / peak : 1.f;
        const auto c = energy * (255.f * scale);
        const int rgb = qRound(c.x()) | (qRound(c.y()) << 8) | (qRound(c.z()) << 16);
        return rgb ? Vertex::Incident + float(std::min(rgb, 0xfffffa)) : 1.f;
    }
};

// Each chunk solves its own halo. No cross-thread writes and no dependence on
// which neighbouring chunks happen to be resident in the viewport.
struct BlockLightField {
    static constexpr int power = World::LavaReach, side = 16 + 2 * power, plane = side * side;
    const int x0, z0;
    VoxelLights lights;

    void bake(const World &w, bool isolated, ChunkMesh &mesh) {
        auto at = [&](int x,int y,int z,int h) -> Block {
            if (!isolated) return w.blockAtHeight(x,y,z,h);
            if (!w.generated) return Air;
            const auto *cell=w.generated->cells.get(w.key(x,y,z));
            return cell ? *cell : Air;
        };
        std::vector<uint8_t> intensity(w.palette.size());
        bool any = false;
        for (size_t b = 0; b < w.palette.size(); ++b) {
            if (!w.models[b] || w.models[b]->emission<=0) continue;
            intensity[b]=uint8_t(std::clamp(qRound(power*w.models[b]->emission),1,power));
            any=true;
        }
        if (!any) return;

        std::vector<bool> seen;
        const int left = std::max(x0, w.originX), right = std::min(x0 + side, w.originX + w.width);
        const int front = std::max(z0, w.originZ), back = std::min(z0 + side, w.originZ + w.depth);
        auto seed = [&](int x, int y, int z, int h) {
            if (!w.contains(x,y,z)) return;
            const Block block=at(x,y,z,h);
            if (!intensity[block]) return;
            if (seen.empty())
                seen.resize(plane * (World::MaxY - World::MinY));
            const int i = (y - World::MinY) * plane + (z - z0) * side + x - x0;
            if (seen[i])
                return;
            seen[i] = true;
            const auto *source=w.palette[block].name=="minecraft:lava" ? w.moltenColumn(x,z) : nullptr;
            lights.add(w, x, y, z, block,
                       source ? std::clamp((power * source->glow + 50) / 100, 0, power) : intensity[block]);
        };
        if (!isolated && w.imported && w.heights.dense)
            for (int z = front; z < back; ++z)
                for (int x = left; x < right; ++x) {
                    const int i = w.column(x,z);
                    const auto &col = w.imported->columns[i];
                    int bottom = World::MinY;
                    for (unsigned j = 0; j < col.count; ++j) {
                        const auto &run = w.imported->runs[col.start+j];
                        if (intensity[run.block]) {
                            const int h = w.height(x,z), shift = h - (*w.heights.dense)[i];
                            for (int y = bottom; y <= run.top; ++y) seed(x,y+shift,z,h);
                        }
                        bottom = run.top + 1;
                    }
                }
        auto gather = [&](const auto &store) {
            if (store.empty()) return;
            for (int cz = (front-w.originZ)/16; cz <= (back-1-w.originZ)/16; ++cz)
                for (int cx = (left-w.originX)/16; cx <= (right-1-w.originX)/16; ++cx)
                    if (const auto *page = store.page(cz*w.chunksX()+cx))
                        for (const auto &[key, block] : *page) {
                            if (!intensity[block]) continue;
                            int x,y,z;
                            w.decode(key,x,y,z);
                            if (x >= left && x < right && z >= front && z < back)
                                seed(x,y,z,w.height(x,z));
                        }
        };
        if (!isolated) {
            gather(w.overrides);
            gather(w.layerCells);
        }
        if (w.generated) gather(w.generated->cells);
        if (lights.buckets.empty())
            return;
        int heights[plane];
        std::fill_n(heights, plane, World::MinY - 2);
        lights.illuminate(w, mesh, [&](int x, int y, int z) -> Block {
            if (x < left || x >= right || z < front || z >= back || !w.contains(x, y, z))
                return Air;
            int &h = heights[(z - z0) * side + x - x0];
            if (h == World::MinY - 2)
                h = w.height(x, z);
            return at(x, y, z, h);
        });
    }
};
} // namespace

void VoxelLights::illuminate(const World &w, ChunkMesh &mesh,
                             const std::function<Block(int, int, int)> &sample) const {
    auto &v = mesh.opaque;
    if (v.empty() || buckets.empty())
        return;
    Receivers faces;
    for (int i = 0; i + 5 < int(v.size()); i += 6) {
        const auto &p = v[i], &q = v[i + 2];
        if (p.a != 1.f)
            continue;
        const int axis = std::abs(p.nx) > .9f ? 0 : std::abs(p.ny) > .9f ? 1 : 2;
        const float n = axis == 0 ? p.nx : axis == 1 ? p.ny : p.nz;
        if (std::abs(n) < .9f)
            continue;
        Key outside{int(std::floor((p.x + q.x) * .5f + .01f * p.nx)),
                    int(std::floor((p.y + q.y) * .5f + .01f * p.ny)),
                    int(std::floor((p.z + q.z) * .5f + .01f * p.nz))};
        const auto [x, y, z] = outside;
        faces[key(x, y, z)].push_back({i, outside, axis, n > 0 ? 1 : -1});
    }
    illuminate(w, faces, sample, Pass::Full, nullptr, &mesh);
}

void VoxelLights::illuminate(const World &w, Receivers &faces,
                             const std::function<Block(int, int, int)> &sample,
                             Pass pass, const std::atomic_bool *cancelled, ChunkMesh *mesh) const {
    constexpr int side = VoxelVolume::side;
    constexpr int reach = World::LavaReach;
    constexpr int cell = 3;
    VoxelVolume volume{w, sample, {}, {}, {}};
    for (auto &[k, group] : faces) {
        if (cancelled && cancelled->load()) return;
        const auto [tx, ty, tz] = k;
        volume.origin = {tx * tile - reach, ty * tile - reach, tz * tile - reach};
        std::vector<const Source *> local;
        for (int x = tx - 1; x <= tx + 1; ++x)
            for (int y = ty - 1; y <= ty + 1; ++y)
                for (int z = tz - 1; z <= tz + 1; ++z) {
                    const auto it = buckets.find({x, y, z});
                    if (it == buckets.end())
                        continue;
                    for (const auto &s : it->second)
                        if (unsigned(s.x - volume.origin[0]) < side &&
                            unsigned(s.y - volume.origin[1]) < side &&
                            unsigned(s.z - volume.origin[2]) < side)
                            local.push_back(&s);
                }
        if (local.empty())
            continue;
        volume.cells.assign(side * side * side, std::numeric_limits<Block>::max());
        std::map<Key, ReceiverLights> lists;
        // Adjacent quads share the same exposed-side samples, even on
        // separately built chunks. Cache the expensive light solve, never
        // averaging the packed RGB integers or mixing opposing normals.
        std::unordered_map<unsigned,float> solved;
        if (mesh) solved.reserve(group.size());
        auto solve = [&](const Key &p, int axis, int sign) {
            const auto [x, y, z] = p;
            const unsigned location = unsigned((x-volume.origin[0]) + side *
                ((z-volume.origin[2]) + side * (y-volume.origin[1])));
            const auto id = location * 6 + 2*axis + (sign>0);
            if (mesh) {
                const auto found = solved.find(id);
                if (found != solved.end()) return found->second;
            }
            const Key center{floorDiv(x, cell) * cell + cell / 2, floorDiv(y, cell) * cell + cell / 2,
                             floorDiv(z, cell) * cell + cell / 2};
            auto [it, added] = lists.try_emplace(center);
            if (added) {
                for (const auto *s : local)
                    it->second.add(*s, center);
                // Keep floating-point accumulation deterministic across hash
                // iteration order and test the nearest lava samples first.
                auto &set = it->second;
                std::sort_heap(set.nearest.begin(), set.nearest.begin() + set.count);
            }
            const float material = it->second.material(volume, p, axis, sign, pass);
            if (mesh) solved.emplace(id, material);
            return material;
        };
        for (auto &face : group) {
            const auto p = face.p;
            const int axis = face.axis, sign = face.sign;
            face.material = solve(p, axis, sign);
            if (!mesh) continue;
            auto *vertices = mesh->opaque.data() + face.index;
            // Skip unlit faces only if the entire corner neighbourhood
            // is in the same empty candidate cell. A dark receiver beside
            // a lit one must still share its boundary samples.
            const int a = (axis+1)%3, b = (axis+2)%3;
            if (face.material==1.f && p[a]==floorDiv(p[a],cell)*cell+1 &&
                p[b]==floorDiv(p[b],cell)*cell+1) {
                Key center=p;
                center[axis]=floorDiv(p[axis],cell)*cell+1;
                if (!lists.at(center).count) continue;
            }
            auto backing = p;
            backing[axis] -= sign;
            const auto block = volume.solid(backing);
            // Keep small models and embedded fragments on their own receiver.
            if (block == Air || volume.solid(p) != Air) {
                for (int j=0; j<6; ++j) vertices[j].a = face.material;
                continue;
            }
            auto openFace = [&](Key other) {
                if (volume.solid(other)!=Air) return false;
                other[axis]-=sign;
                const auto surface=volume.solid(other);
                return surface!=Air && w.models[surface]->emission<=0;
            };
            float corners[4]{};
            for (int j=0; j<6; ++j) {
                auto &v=vertices[j];
                const float pos[]{v.x,v.y,v.z};
                const int da=pos[a] > p[a]+.5f ? 1 : -1;
                const int db=pos[b] > p[b]+.5f ? 1 : -1;
                auto &value=corners[(da>0)*2+(db>0)];
                if (value==0) {
                    auto u=p, t=p, diag=p;
                    u[a]+=da;
                    t[b]+=db;
                    diag[a]+=da;
                    diag[b]+=db;
                    // Reject the diagonal across a closed edge. A wall, step,
                    // lamp or hole splits the receiver footprint.
                    const bool acrossU=openFace(u), acrossT=openFace(t);
                    int n=0, r=0, g=0, blue=0;
                    auto add=[&](float packed) {
                        const int rgb=int(std::max(0.f,packed-Vertex::Incident));
                        r+=rgb & 255;
                        g+=(rgb>>8) & 255;
                        blue+=rgb>>16;
                        ++n;
                    };
                    add(face.material);
                    if (acrossU) add(solve(u,axis,sign));
                    if (acrossT) add(solve(t,axis,sign));
                    if (acrossU && acrossT && openFace(diag)) add(solve(diag,axis,sign));
                    const int rgb=((r+n/2)/n) | (((g+n/2)/n)<<8) | (((blue+n/2)/n)<<16);
                    value=rgb ? Vertex::Incident+float(std::min(rgb,0xfffffa)) : 1.f;
                }
                v.a=value;
            }
        }
    }
}

MeshPtr buildChunkMesh(const World &w, int cx, int cz, uint64_t rev, bool creationOnly, bool isolatedAsset,
                       bool omitObjects, bool overlayOnly) {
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
    if (w.heights.partitions && !w.visiblePartition(cx*16,cz*16)) return mesh;
    // Evaluate procedural heights once for this chunk and its face-neighbour border.
    int heights[18][18];
    for (int z = 0; z < 18; ++z)
        for (int x = 0; x < 18; ++x)
            heights[z][x] = w.visiblePartition(cx*16+x-1,cz*16+z-1)
                            ? w.height(cx*16+x-1,cz*16+z-1) : World::MinY-1;
    auto blockAt = [&](int x, int y, int z) -> Block {
        if (w.heights.partitions && !w.visiblePartition(x,z)) return Air;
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
    bool buriedCull = !w.imported;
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
            if (distantPatch && v != Water) {
                const auto *kind = w.generated->geometryCells.get(k);
                if (kind && *kind != 2) continue;
            } // Far assets and their foundations are represented by LOD/surface tiles.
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
    if (w.generated && !overlayOnly)
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                int gx = cx - w.originX / 16 + dx, gz = cz - w.originZ / 16 + dz;
                if (gx < 0 || gz < 0 || gx >= w.chunksX() || gz >= w.chunksZ())
                    continue;
                if (const auto *page = w.generated->cells.page(gz * w.chunksX() + gx))
                    markCells(*page);
            }
    HazeBins haze;
    for (int z = cz * 16; z < cz * 16 + 16; ++z)
        for (int x = cx * 16; x < cx * 16 + 16; ++x)
            maxY = std::max(maxY, w.columnTop(x,z,heights[z - cz * 16 + 1][x - cx * 16 + 1]) + 1);
    for (int z = cz * 16; z < cz * 16 + 16; ++z)
        for (int x = cx * 16; x < cx * 16 + 16; ++x) {
            if (!w.visiblePartition(x, z))
                continue;
            const int lx = x - cx * 16, lz = z - cz * 16;
            const int surface =
                buriedCull ? std::min({heights[lz + 1][lx + 1], heights[lz][lx + 1], heights[lz + 2][lx + 1],
                                       heights[lz + 1][lx], heights[lz + 1][lx + 2]})
                           : World::MinY;
            for (int y = World::MinY; y < std::min(World::MaxY, maxY); ++y) {
                if ((creationOnly || overlayOnly) && !exceptions[lz][lx].test(y - World::MinY))
                    continue;
                if (y > World::MinY && y < surface && !exceptions[lz][lx].test(y - World::MinY))
                    continue;
                // Match editedTerrainChunks: dry basins and imported air can
                // have visible overlay cells below the global sea level.
                if (overlayOnly && ((!w.overrides.contains(w.key(x, y, z)) &&
                                     !w.layerCells.contains(w.key(x, y, z))) ||
                                    w.naturalBlock(x,y,z,heights[lz + 1][lx + 1]) != Air))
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
                // Elevated decks and tunnel linings (2) have no independent mesh.
                if (const auto *kind = omitObjects && w.generated ? w.generated->geometryCells.get(cellKey) : nullptr;
                    kind && *kind != 2 && !w.generated->objectCells.contains(cellKey) &&
                    !w.generated->heights.contains(w.column(x, z)))
                    continue;
                const auto &m = *w.models[b];
                const bool molten = m.emission == 1 && w.palette[b].name == "minecraft:lava" && (w.imported || w.moltenColumn(x,z)) &&
                                    y == w.columnTop(x, z, heights[lz + 1][lx + 1]) &&
                                    w.isAir(blockAt(x, y + 1, z));
                const bool water = isWaterBlock(w, b);
                const float cellHeight = liquidCellHeight(w, b, x, y, z, blockAt);
                auto &vertices = water ? mesh->water : m.translucent ? mesh->transparent : mesh->opaque;
                const bool generatedSolid =
                    distantPatch && w.generated->geometryCells.contains(w.key(x, y, z)) &&
                    !w.generated->objectCells.contains(w.key(x, y, z)) && !w.explicitOverride(w.key(x, y, z));
                const auto start = vertices.size();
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
                    float base = 0;
                    if (face.cull >= 0) {
                        const auto &n = normals[face.cull];
                        Block nb = blockAt(x + n[0], y + n[1], z + n[2]);
                        // Movable assets have separate meshes. Keep terrain
                        // contact faces so dragging an asset cannot reveal a hole.
                        const auto neighborKey = w.key(x + n[0], y + n[1], z + n[2]);
                        // A blended contact quad would also be visible from behind
                        // through the ice. Keep the real neighbour for these faces.
                        if (omitObjects && (!m.translucent || b == Water) &&
                            w.contains(x + n[0], y + n[1], z + n[2]) && w.generated &&
                            w.generated->objectCells.contains(neighborKey) &&
                            !w.explicitOverride(neighborKey))
                            nb = Air;
                        base = faceBase(w, b, cellHeight, nb, x+n[0], y+n[1], z+n[2], n[1] == 0, blockAt);
                        if (base >= cellHeight)
                            continue;
                    }
                    auto color = water ? waterColor : face.color;
                    if (distantPatch && !water) {
                        auto [it, added] = distantColors.try_emplace(b);
                        if (added)
                            it->second = surfaceColor(w, b);
                        color = it->second;
                        color.setW(face.color.w());
                    }
                    if(water)color=w.waterVertex(color,x,z);
                    else if(distantPatch)color=w.tintSurface(color,b,x,z);
                    else if(b==Grass && face.normal.y()>.5f && w.markedBiomeAt(x,z)==World::Unmarked)
                        color=w.grassColor(color,x,z);
                    else color=w.tintFace(color,face.tint,x,z);
                    if (!water)
                        color.setW(molten ? Vertex::ExposedLava : Vertex::material(m, face));
                    const auto n = face.unshaded ? QVector3D(0, 1, 0) : face.normal;
                    for (int t : tri) {
                        const auto &p = face.points[t];
                        auto c = color;
                        if (water) {
                            // Encode the column's water depth in the alpha lane.
                            // The water shader turns this into depth-dependent
                            // absorption and shoreline foam.
                            const int columnHeight = heights[lz + 1][lx + 1];
                            c.setW(std::clamp(float((w.seaExcluded(x,z) ? y : std::max(y,w.seaLevel)) - columnHeight) / 64.f, 0.f, 1.f));
                        }
                        const float py = base + (cellHeight - base) * p.y();
                        vertices.push_back({x + p.x(), y + py, z + p.z(), n.x(), n.y(), n.z(), c.x(),
                                            c.y(), c.z(), c.w(), distantPatch ? -1.f : face.uv[t].x(),
                                            distantPatch ? -1.f : face.uv[t].y()});
                    }
                }
                if (m.emission > 0 && (vertices.size() != start || m.faces.empty())) {
                    const auto *source = w.palette[b].name == "minecraft:lava" ? w.moltenColumn(x,z) : nullptr;
                    haze.add(w,b,x,y,z,m.emission*(source ? source->glow*.01f : 1.f));
                }
            }
        }
    haze.finish(*mesh);
    if (!mesh->opaque.empty()) {
        BlockLightField light{cx * 16 - BlockLightField::power, cz * 16 - BlockLightField::power, {}};
        light.bake(w, isolatedAsset, *mesh);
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
