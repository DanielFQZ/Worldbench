#include "FullMapRender.h"
#include "Mesh.h"
#include "SkyImage.h"
#include <QColor>
#include <QElapsedTimer>
#include <algorithm>
#include <array>
#include <mutex>
#include <numeric>
#include <stdexcept>
#include <thread>
#include <unordered_map>

namespace wb {
namespace {
constexpr float Pi = 3.14159265359f;
QVector3D rgb(const QString &name) {
    const QColor c(name);
    return {c.redF(), c.greenF(), c.blueF()};
}
QVector3D mul(QVector3D a, QVector3D b) {
    return {a.x() * b.x(), a.y() * b.y(), a.z() * b.z()};
}
QVector3D mix(QVector3D a, QVector3D b, float t) {
    return a * (1 - t) + b * t;
}
QVector3D tone(QVector3D a) {
    return {a.x() / (1 + a.x() * .35f), a.y() / (1 + a.y() * .35f), a.z() / (1 + a.z() * .35f)};
}
float smooth(float a, float b, float v) {
    float t = std::clamp((v - a) / (b - a), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}
float fract(float v) {
    return v - std::floor(v);
}
float cloudHash(float x, float y) {
    x = fract(x * 123.34f);
    y = fract(y * 456.21f);
    float d = x * (x + 45.32f) + y * (y + 45.32f);
    return fract((x + d) * (y + d));
}
float noise(float x, float y) {
    float ix = std::floor(x), iy = std::floor(y), fx = smooth(0, 1, fract(x)), fy = smooth(0, 1, fract(y));
    return std::lerp(std::lerp(cloudHash(ix, iy), cloudHash(ix + 1, iy), fx),
                     std::lerp(cloudHash(ix, iy + 1), cloudHash(ix + 1, iy + 1), fx), fy);
}
struct Box {
    QVector3D lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    void add(QVector3D p) {
        for (int a = 0; a < 3; ++a) {
            lo[a] = std::min(lo[a], p[a]);
            hi[a] = std::max(hi[a], p[a]);
        }
    }
    bool intersect(QVector3D origin, QVector3D direction, float limit, float &near) const {
        near = 0;
        float far = limit;
        for (int a = 0; a < 3; ++a) {
            if (std::abs(direction[a]) < 1e-12f) {
                if (origin[a] < lo[a] || origin[a] > hi[a])
                    return false;
            } else {
                float t0 = (lo[a] - origin[a]) / direction[a], t1 = (hi[a] - origin[a]) / direction[a];
                if (t0 > t1)
                    std::swap(t0, t1);
                near = std::max(near, t0);
                far = std::min(far, t1);
            }
        }
        return near <= far && far >= 0;
    }
};
QVector3D position(const Vertex &v) {
    return {v.x, v.y, v.z};
}
struct Triangle {
    const Vertex *a, *b, *c;
    bool water;
    bool blended = false;
};
struct Node {
    Box box;
    int left = -1, right = -1, first = 0, count = 0;
};
struct Geometry {
    MeshPtr mesh;
    std::vector<Triangle> triangles;
    std::vector<Node> nodes;
    uint64_t last = 0;
    int build(int begin, int end) {
        const int id = int(nodes.size());
        nodes.emplace_back();
        Box bounds, centers;
        for (int n = begin; n < end; ++n) {
            const auto &t = triangles[n];
            bounds.add(position(*t.a));
            bounds.add(position(*t.b));
            bounds.add(position(*t.c));
            centers.add((position(*t.a) + position(*t.b) + position(*t.c)) / 3);
        }
        nodes[id].box = bounds;
        if (end - begin <= 8) {
            nodes[id].first = begin;
            nodes[id].count = end - begin;
            return id;
        }
        const auto size = centers.hi - centers.lo;
        int axis = size.x() > size.y() ? 0 : 1;
        if (size.z() > size[axis])
            axis = 2;
        const int mid = (begin + end) / 2;
        std::nth_element(triangles.begin() + begin, triangles.begin() + mid, triangles.begin() + end,
                         [axis](const auto &a, const auto &b) {
                             return position(*a.a)[axis] + position(*a.b)[axis] + position(*a.c)[axis] <
                                    position(*b.a)[axis] + position(*b.b)[axis] + position(*b.c)[axis];
                         });
        const int left = build(begin, mid), right = build(mid, end);
        nodes[id].left = left;
        nodes[id].right = right;
        return id;
    }
    uint64_t bytes() const {
        return (mesh->opaque.capacity() + mesh->transparent.capacity() + mesh->water.capacity()) *
                   sizeof(Vertex) +
               mesh->opaqueIndices.capacity() * 4 + triangles.capacity() * sizeof(Triangle) +
               nodes.capacity() * sizeof(Node);
    }
};
struct Contact {
    bool valid = false, water = false;
    float reflectance = 0;
    float distance = 1e30f;
    QVector3D point, normal, color;
    float alpha = 1, emission = 0;
    QVector3D incident;
};
struct Renderer {
    const World &world;
    const FullMapRenderOptions &options;
    std::atomic_bool &cancel;
    const std::vector<QImage> &mips;
    const QImage &skyImage;
    const Environment lighting;
    uint64_t cacheLimit, cacheBytes = 0, peak = 0, serial = 0, built = 0, rays = 0;
    float overhang = 0;
    std::unordered_map<int, std::unique_ptr<Geometry>> geometry;
    std::unordered_map<int, Box> bounds;
    std::unordered_map<int, uint64_t> boundsLast;
    uint64_t boundsSerial = 0;
    QVector3D skyColor, groundColor, horizonColor, sunColor, sun;
    Renderer(const World &w, const FullMapRenderOptions &o, std::atomic_bool &c, const std::vector<QImage> &m,
             const QImage &sky, uint64_t limit)
        : world(w), options(o), cancel(c), mips(m), skyImage(sky), lighting(w.environment.lighting()), cacheLimit(limit),
          skyColor(rgb(lighting.skyColor)), groundColor(rgb(lighting.groundColor)),
          horizonColor(rgb(lighting.horizonColor)), sunColor(rgb(lighting.sunColor)),
          sun(lighting.sunDirection()) {
        for (const auto &model : w.models)
            for (const auto &f : model->faces)
                for (const auto &p : f.points)
                    for (int axis = 0; axis < 3; ++axis)
                        overhang = std::max(overhang, std::max(-p[axis], p[axis] - 1));
        if (overhang > 32)
            throw std::runtime_error("资源模型外伸超过32格，无法在当前精确渲染预算内处理");
    }
    Box chunkBounds(int id) {
        if (auto it = bounds.find(id); it != bounds.end())
            return it->second;
        const int x0 = world.originX + id % world.chunksX() * 16,
                  z0 = world.originZ + id / world.chunksX() * 16;
        int top = world.environment.water ? world.seaLevel : World::MinY;
        for (int z = z0; z < std::min(z0 + 16, world.originZ + world.depth); ++z)
            for (int x = x0; x < std::min(x0 + 16, world.originX + world.width); ++x)
                top = std::max(top, world.columnTop(x,z,world.height(x, z)));
        auto include = [&](const auto &store) {
            if (const auto *page = store.page(id))
                for (const auto &[key, block] : *page) {
                    int x, y, z;
                    world.decode(key, x, y, z);
                    if (!world.isAir(block))
                        top = std::max(top, y);
                }
        };
        include(world.overrides);
        include(world.layerCells);
        if (world.generated)
            include(world.generated->cells);
        // Native block geometry uses the composed column heights above, plus
        // explicit/generated cells. An instance's global maximum is unrelated
        // to this chunk and causes rays through empty sky to build its mesh.
        // Model overhang is added below, matching buildChunkMesh's vertex positions.
        Box box;
        box.lo = {x0 - overhang, float(World::MinY) - overhang, z0 - overhang};
        box.hi = {std::min(x0 + 16, world.originX + world.width) + overhang, top + 1 + overhang,
                  std::min(z0 + 16, world.originZ + world.depth) + overhang};
        // Bounds are tiny; cap them separately to keep 16K/long renders bounded.
        if (bounds.size() >= 65536) {
            const int oldest =
                std::min_element(boundsLast.begin(), boundsLast.end(), [](const auto &a, const auto &b) {
                    return a.second < b.second;
                })->first;
            bounds.erase(oldest);
            boundsLast.erase(oldest);
        }
        bounds.emplace(id, box);
        boundsLast[id] = ++boundsSerial;
        return box;
    }
    Geometry &mesh(int id) {
        if (auto it = geometry.find(id); it != geometry.end()) {
            it->second->last = ++serial;
            return *it->second;
        }
        auto next = std::make_unique<Geometry>();
        next->mesh = buildChunkMesh(world, world.originX / 16 + id % world.chunksX(),
                                    world.originZ / 16 + id / world.chunksX(), 1);
        const auto &m = *next->mesh;
        if (m.opaqueIndices.empty())
            for (size_t n = 0; n < m.opaque.size(); n += 3)
                next->triangles.push_back({&m.opaque[n], &m.opaque[n + 1], &m.opaque[n + 2], false});
        for (size_t n = 0; n < m.opaqueIndices.size(); n += 3)
            next->triangles.push_back({&m.opaque[m.opaqueIndices[n]], &m.opaque[m.opaqueIndices[n + 1]],
                                       &m.opaque[m.opaqueIndices[n + 2]], false});
        for (size_t n = 0; n < m.transparent.size(); n += 3)
            next->triangles.push_back(
                {&m.transparent[n], &m.transparent[n + 1], &m.transparent[n + 2], false, true});
        if (world.environment.water)
            for (size_t n = 0; n < m.water.size(); n += 3)
                next->triangles.push_back({&m.water[n], &m.water[n + 1], &m.water[n + 2], true});
        if (!next->triangles.empty())
            next->build(0, int(next->triangles.size()));
        const uint64_t bytes = next->bytes();
        // Include the new geometry while the old LRU entries still exist.
        peak = std::max(peak, cacheBytes + bytes);
        if (bytes > cacheLimit)
            throw std::runtime_error("单个精确区块超过离屏渲染缓存预算，请降低资源模型复杂度");
        while (cacheBytes + bytes > cacheLimit && !geometry.empty()) {
            const auto oldest =
                std::min_element(geometry.begin(), geometry.end(), [](const auto &a, const auto &b) {
                    return a.second->last < b.second->last;
                });
            cacheBytes -= oldest->second->bytes();
            geometry.erase(oldest);
        }
        next->last = ++serial;
        cacheBytes += bytes;
        peak = std::max(peak, cacheBytes);
        ++built;
        return *geometry.emplace(id, std::move(next)).first->second;
    }
    QVector4D texture(float u, float v, float distance) const {
        if (u < 0)
            return {1, 1, 1, 1};
        const float footprint = distance * 1.1547f / options.height * 32;
        const int level =
            std::clamp(int(std::floor(std::log2(std::max(1.f, footprint)))), 0, int(mips.size()) - 1);
        const auto &image = mips[level];
        const int x = std::clamp(int(u * image.width()), 0, image.width() - 1),
                  y = std::clamp(int(v * image.height()), 0, image.height() - 1);
        const auto c = image.pixelColor(x, y);
        return {c.redF(), c.greenF(), c.blueF(), c.alphaF()};
    }
    void intersect(Geometry &g, QVector3D origin, QVector3D dir, Contact &hit, bool skipWater) {
        if (g.nodes.empty())
            return;
        std::array<int, 128> stack;
        int size = 1;
        stack[0] = 0;
        while (size) {
            const auto &node = g.nodes[stack[--size]];
            float near;
            if (!node.box.intersect(origin, dir, hit.distance, near))
                continue;
            if (!node.count) {
                if (size + 2 > int(stack.size()))
                    throw std::runtime_error("精确模型层次超过遍历预算");
                stack[size++] = node.left;
                stack[size++] = node.right;
                continue;
            }
            for (int n = node.first; n < node.first + node.count; ++n) {
                const auto &t = g.triangles[n];
                if (skipWater && t.water)
                    continue;
                const auto a = position(*t.a), e1 = position(*t.b) - a, e2 = position(*t.c) - a,
                           h = QVector3D::crossProduct(dir, e2);
                const float det = QVector3D::dotProduct(e1, h);
                if (std::abs(det) < 1e-9f)
                    continue;
                const auto s = origin - a;
                const float u = QVector3D::dotProduct(s, h) / det;
                if (u < 0 || u > 1)
                    continue;
                const auto q = QVector3D::crossProduct(s, e1);
                const float v = QVector3D::dotProduct(dir, q) / det;
                if (v < 0 || u + v > 1)
                    continue;
                const float distance = QVector3D::dotProduct(e2, q) / det;
                if (distance < .002f || distance >= hit.distance)
                    continue;
                const float w = 1 - u - v;
                const auto tex = texture(t.a->u * w + t.b->u * u + t.c->u * v,
                                         t.a->v * w + t.b->v * u + t.c->v * v, distance);
                const float material = t.a->a * w + t.b->a * u + t.c->a * v;
                // Negative values in the opaque pass still mean cutout
                // sheets. Only the blended pass uses closed-volume tags.
                const bool ice = t.blended && t.a->a == Vertex::IceSurface;
                const bool glass = t.blended && t.a->a == Vertex::GlassSurface;
                const bool optical = ice || glass;
                const bool cutout = !t.blended && material < 0;
                const float coverage = ice ? .68f : glass ? (t.a->u <= 0 ? .20f : .54f)
                                                           : std::min(1.f, std::abs(material));
                const float alpha = tex.w() * coverage;
                if (optical && dir.x()*t.a->nx + dir.y()*t.a->ny + dir.z()*t.a->nz >= 0.f)
                    continue;
                if (!optical && !t.water && alpha < (cutout ? .35f : .05f))
                    continue;
                hit.valid = true;
                hit.distance = distance;
                hit.water = t.water;
                hit.point = origin + dir * distance;
                hit.normal = QVector3D(t.a->nx * w + t.b->nx * u + t.c->nx * v,
                                       t.a->ny * w + t.b->ny * u + t.c->ny * v,
                                       t.a->nz * w + t.b->nz * u + t.c->nz * v)
                                 .normalized();
                hit.color = mul(tex.toVector3D(),
                                {t.a->r * w + t.b->r * u + t.c->r * v, t.a->g * w + t.b->g * u + t.c->g * v,
                                 t.a->b * w + t.b->b * u + t.c->b * v});
                hit.alpha = cutout ? 1.f : alpha;
                hit.reflectance = ice ? .02f : glass ? .04f : 0.f;
                hit.incident=Vertex::incident(t.a->a)*w+Vertex::incident(t.b->a)*u+Vertex::incident(t.c->a)*v;
                hit.emission = t.blended || material > 4.5f
                                   ? 0.f : std::clamp(std::abs(material) - 1.f, 0.f, 1.f);
            }
        }
    }
    Contact trace(QVector3D origin, QVector3D dir, bool skipWater = false) {
        ++rays;
        Contact hit;
        Box worldBox;
        worldBox.lo = {world.originX - overhang, float(World::MinY) - overhang, world.originZ - overhang};
        worldBox.hi = {world.originX + world.width + overhang, float(World::MaxY) + overhang,
                       world.originZ + world.depth + overhang};
        float start;
        if (!worldBox.intersect(origin, dir, 1e30f, start))
            return hit;
        const auto p = origin + dir * (start + .001f);
        int cx = int(std::floor((p.x() - world.originX) / 16)),
            cz = int(std::floor((p.z() - world.originZ) / 16));
        const int sx = dir.x() >= 0 ? 1 : -1, sz = dir.z() >= 0 ? 1 : -1,
                  halo = int(std::ceil(overhang / 16));
        const float dx = std::abs(dir.x()) < 1e-10f ? 1e30f : std::abs(16 / dir.x()),
                    dz = std::abs(dir.z()) < 1e-10f ? 1e30f : std::abs(16 / dir.z());
        float tx = dx == 1e30f ? dx : (world.originX + (cx + (sx > 0)) * 16 - origin.x()) / dir.x();
        float tz = dz == 1e30f ? dz : (world.originZ + (cz + (sz > 0)) * 16 - origin.z()) / dir.z();
        std::set<int> visited;
        for (int step = 0; step < world.chunksX() + world.chunksZ() + 2 * halo + 4; ++step) {
            if (cancel.load())
                return {};
            if (cx < -halo || cz < -halo || cx >= world.chunksX() + halo || cz >= world.chunksZ() + halo)
                break;
            for (int z = cz - halo; z <= cz + halo; ++z)
                for (int x = cx - halo; x <= cx + halo; ++x) {
                    if (x < 0 || z < 0 || x >= world.chunksX() || z >= world.chunksZ())
                        continue;
                    const int id = z * world.chunksX() + x;
                    if (!visited.insert(id).second)
                        continue;
                    float near;
                    if (chunkBounds(id).intersect(origin, dir, hit.distance, near))
                        intersect(mesh(id), origin, dir, hit, skipWater);
                }
            const float next = std::min(tx, tz);
            if (next >= hit.distance || next >= 1e29f)
                break;
            if ((origin + dir * next).y() < worldBox.lo.y() || (origin + dir * next).y() > worldBox.hi.y())
                break;
            if (tx < tz) {
                cx += sx;
                tx += dx;
            } else {
                cz += sz;
                tz += dz;
            }
        }
        return hit;
    }
    QVector3D sky(QVector3D ray) const {
        const auto &e = lighting;
        if (!e.enabled)
            return rgb("#1f2c39");
        const float longitude = std::atan2(ray.z(), ray.x()) / (2 * Pi) + .5f,
                    latitude = .5f - std::asin(std::clamp(ray.y(), -1.f, 1.f)) / Pi;
        const auto zenith = mul(skyColor, e.night ? QVector3D(.55f,.6f,.72f) : QVector3D(.84f,.96f,1.04f));
        const auto horizon = horizonColor * (e.night ? .86f : 1.33f);
        QVector3D color = e.sky ? mix(horizon, zenith, std::pow(std::clamp(ray.y(), 0.f, 1.f), .58f))
                                : QVector3D(.06f, .08f, .11f);
        if (ray.y() < 0 && e.sky)
            color = mix(horizon, groundColor, std::clamp(-ray.y() * 1.65f, 0.f, 1.f));
        const float alignment = std::max(0.f, QVector3D::dotProduct(ray, sun));
        if (e.atmosphere) {
            const float haze = e.haze / 100.f;
            color = mix(color, horizon, std::exp(-std::abs(ray.y()) * std::lerp(8.f, 1.5f, haze)) * haze);
        }
        if (e.night && e.sky && ray.y() > 0) {
            const auto scale = 360.f / (1 + ray.y());
            const float x = ray.x()*scale, y = ray.z()*scale;
            const float seed = cloudHash(std::floor(x), std::floor(y));
            color += QVector3D(.93f,.96f,1) * smooth(.979f,1,seed) *
                     (1-smooth(.04f,.30f,std::hypot(fract(x)-.5f,fract(y)-.5f))) * smooth(.02f,.32f,ray.y());
        }
        if (e.sun) {
            const float halo = std::pow(alignment,10.f)*.15f + std::pow(alignment,95.f)*.64f +
                               std::pow(alignment,640.f)*1.2f;
            color += sunColor * (e.sunIntensity / 100.f) *
                     (halo + smooth(.99965f,.99985f,alignment)*(e.night ? 8.f : 2.f));
        }
        if (!skyImage.isNull() && e.sky) {
            const auto c =
                skyImage.pixelColor(std::clamp(int(longitude * skyImage.width()), 0, skyImage.width() - 1),
                                    std::clamp(int(latitude * skyImage.height()), 0, skyImage.height() - 1));
            color = {c.redF(), c.greenF(), c.blueF()};
            if (e.night) color = mul(color, {.018f, .038f, .095f});
            color *= std::exp2(e.exposure / 10.f);
            return {std::pow(color.x() / (1 + color.x()), 1 / 2.2f),
                    std::pow(color.y() / (1 + color.y()), 1 / 2.2f),
                    std::pow(color.z() / (1 + color.z()), 1 / 2.2f)};
        }
        if (e.clouds && e.sky && ray.y() > 0) {
            const float drift = float(options.time) * (e.cloudSpeed / 100.f);
            const float scale = 3.3f / (ray.y()+.135f);
            const float x = ray.x()*scale+drift*.003f+11.7f, y = ray.z()*scale-drift*.0018f+7.4f;
            const float field = noise(x,y)*.62f + noise(x*2.07f+17.2f,y*2.07f-8.4f)*.28f +
                                noise(x*4.13f-4.7f,y*4.13f+23.1f)*.10f + .045f*(noise(x*9.6f,y*9.6f)-.5f);
            const float density = e.cloudDensity / 100.f;
            const float cover = smooth(.72f-.31f*density,.86f-.31f*density,field);
            const float veil = smooth(.36f,.78f,noise(x*.28f+7.2f,y*1.4f+7.2f))*.23f;
            const float opacity = std::clamp((cover+veil)*smooth(0,.08f,ray.y())*std::min(1.f,density*4),0.f,1.f);
            const float edge = std::clamp((field-noise(x+sun.x()*.14f,y+sun.z()*.14f))*.8f+.55f,0.f,1.f);
            const auto tint = e.night ? mix(zenith,horizon,edge)
                                      : mix({.77f,.87f,1.03f},{1.62f,1.62f,1.62f},edge+alignment*.15f);
            color = mix(color,tint,opacity);
        }
        return tone(color * std::exp2(e.exposure / 10.f));
    }
    QVector3D color(QVector3D origin, QVector3D direction, int bounce = 0) {
        const auto &e = lighting;
        QVector3D accumulated;
        float transmission = 1;
        for (int layer = 0; layer < 64 && transmission > .005f; ++layer) {
            const auto hit = trace(origin, direction, bounce > 0);
            if (!hit.valid)
                return accumulated + sky(direction) * transmission;
            auto n = hit.normal;
            const float exposure = std::exp2(e.exposure / 10.f);
            QVector3D shaded;
            if (hit.water) {
                const auto under = trace(hit.point + direction * .01f, direction, true);
                const auto below =
                    under.valid ? color(hit.point + direction * .01f, direction, 1) : sky(direction);
                const float waterDepth = under.valid ? under.distance : 200.f;
                const float fog = 1 - std::exp(-e.waterFogDensity / 100.f * .08f *
                                               std::max(0.f, waterDepth - e.waterFogStart));
                auto water = mix(below, rgb(e.waterFogColor), fog);
                if (e.waterWaves) {
                    const float density = std::lerp(.03f, .25f, e.waveDensity / 100.f),
                                strength = e.waveStrength / 100.f * .22f;
                    const float time = float(options.time) * std::lerp(.25f, 2.f, e.waveSpeed / 100.f);
                    n = (n + QVector3D(std::sin(hit.point.x() * density + time * .2f) * strength, 0,
                                       std::cos(hit.point.z() * density - time * .16f) * strength))
                            .normalized();
                }
                const float facing = std::abs(QVector3D::dotProduct(direction, n)),
                            fresnel = .02f + .98f * std::pow(1 - facing, 5.f);
                const auto reflected =
                    (direction - n * (2 * QVector3D::dotProduct(direction, n))).normalized();
                const auto reflection = e.waterReflections && bounce == 0
                                            ? color(hit.point + n * .015f, reflected, 1)
                                            : sky(reflected);
                water = mix(water, mul(reflection, rgb(e.waterReflectionColor)), fresnel);
                auto waterTint=rgb(e.waterSurfaceColor);
                if(world.biomeMarkers) {
                    const auto p=hit.point-hit.normal*.001f;
                    waterTint=world.tintFace(QVector4D(waterTint,1),BiomeTint::Water,
                                             int(std::floor(p.x())),int(std::floor(p.z()))).toVector3D();
                }
                shaded = mix(water, waterTint, .12f);
                const float depth = under.valid ? std::max(0.f, hit.point.y() - under.point.y()) : 200.f;
                const float foam = (1 - smooth(0, float(std::max(1, e.waterFoamWidth)), depth)) *
                                   e.waterFoamStrength / 100.f;
                shaded = mix(shaded, rgb(e.waterFoamColor), foam);
                return accumulated + shaded * transmission;
            }
            if (e.enabled) {
                const auto ambient =
                    mix(groundColor, skyColor, n.y() * .5f + .5f) * (e.sky ? e.skyIntensity / 100.f : 0);
                float light =
                    std::max(0.f, QVector3D::dotProduct(n, sun)) * (e.sun ? e.sunIntensity / 100.f : 0);
                if (light > 0 && e.shadows) {
                    auto from = hit.point + sun * .015f;
                    for (int layer = 0; layer < 64 && light > .005f; ++layer) {
                        const auto shadow = trace(from, sun, true);
                        if (!shadow.valid)
                            break;
                        light *= 1 - std::clamp(shadow.alpha, 0.f, 1.f);
                        from = shadow.point + sun * .015f;
                        if (layer == 63 && light > .005f)
                            throw std::runtime_error("阴影穿过超过64层透明面，未输出不完整图片");
                    }
                }
                shaded = (mul(hit.color, ambient + sunColor * light +
                                      hit.incident) +
                          hit.color * (1.45f * hit.emission)) * exposure;
                if (e.atmosphere) {
                    const float haze = e.haze / 100.f, density = (haze + 63 * std::pow(haze, 4.f)) / 16000;
                    const float fog = 1 - std::exp(-(hit.point - options.camera).length() * density);
                    const float glow = std::pow(std::max(0.f, QVector3D::dotProduct(direction, sun)), 16.f) *
                                       (e.sun ? e.sunIntensity / 100.f : 0) * .22f;
                    shaded = mix(shaded, (horizonColor + sunColor * glow) * exposure, fog);
                }
                shaded = tone(shaded);
            } else
                shaded = hit.color *
                         (.52f + .48f * hit.emission + .48f * std::max(0.f, QVector3D::dotProduct(
                                                          n, QVector3D(-.45f, .85f, .3f).normalized())));
            if (!e.enabled && !hit.incident.isNull())
                shaded += mul(hit.color,hit.incident)*.5f;
            if (hit.reflectance > 0) {
                const float facing = std::clamp(-QVector3D::dotProduct(direction,n),0.f,1.f);
                const float fresnel = hit.reflectance + (1-hit.reflectance)*std::pow(1-facing,5.f);
                const auto reflected = direction + n * (2*facing);
                accumulated += sky(reflected) * (transmission * fresnel);
                transmission *= 1-fresnel;
            }
            accumulated += shaded * (transmission * hit.alpha);
            transmission *= 1 - hit.alpha;
            if (transmission <= .005f)
                return accumulated;
            origin = hit.point + direction * .01f;
        }
        if (transmission > .005f)
            throw std::runtime_error("视线穿过超过64层透明面，未输出不完整图片");
        return accumulated;
    }
};
} // namespace
FullMapRenderResult renderFullMap(const World &world, const FullMapRenderOptions &options,
                                  std::atomic_bool &cancel, const std::function<void(int)> &progress) {
    FullMapRenderResult result;
    QElapsedTimer elapsed;
    elapsed.start();
    if (options.width < 64 || options.height < 64 || options.width > 4096 || options.height > 4096 ||
        (options.samples != 1 && options.samples != 4)) {
        result.error = "精确渲染尺寸需为64…4096像素，采样为1或4";
        return result;
    }
    bool invertible = false;
    const auto inverse = options.viewProjection.inverted(&invertible);
    if (!invertible || !std::isfinite(options.camera.lengthSquared())) {
        result.error = "渲染相机无效";
        return result;
    }
    const auto cancelled = [&] {
        if (!cancel.load()) return false;
        result.cancelled = true;
        result.milliseconds = elapsed.elapsed();
        return true;
    };
    if (cancelled()) return result;
    try {
        std::vector<QImage> mips{world.assets ? world.assets->atlas : whiteAtlas()};
        while (mips.size() < 6 && mips.back().width() > 1 && mips.back().height() > 1)
            mips.push_back(mips.back().scaled(std::max(1, mips.back().width() / 2),
                                              std::max(1, mips.back().height() / 2), Qt::IgnoreAspectRatio,
                                              Qt::SmoothTransformation));
        if (cancelled()) return result;
        QImage skyImage;
        if (world.environment.enabled && !world.environment.skyTexturePath.isEmpty()) {
            skyImage = loadSkyImage(world.environment.skyTexturePath, result.error);
            if (skyImage.isNull())
                return result;
        }
        if (cancelled()) return result;
        result.image = QImage(options.width, options.height, QImage::Format_RGB32);
        if (result.image.isNull())
            throw std::bad_alloc();
        auto *pixels = reinterpret_cast<QRgb *>(result.image.bits());
        const int stride = result.image.bytesPerLine() / 4;
        const int tile = 16, nx = (options.width + tile - 1) / tile, nz = (options.height + tile - 1) / tile,
                  total = nx * nz;
        const int workers = std::clamp(options.workers, 1, 8);
        std::atomic_int next{0}, done{0};
        int reported = 0;
        std::atomic_bool failed{false};
        std::mutex lock;
        std::vector<std::jthread> threads;
        threads.reserve(workers);
        for (int worker = 0; worker < workers; ++worker)
            threads.emplace_back([&] {
                try {
                    Renderer render(world, options, cancel, mips, skyImage, 256ull * 1024 * 1024 / workers);
                    for (int id; (id = next.fetch_add(1)) < total && !cancel.load() && !failed.load();) {
                        for (int y = id / nx * tile;
                             y < std::min(options.height, id / nx * tile + tile) && !cancel.load(); ++y)
                            for (int x = id % nx * tile; x < std::min(options.width, id % nx * tile + tile);
                                 ++x) {
                                QVector3D color;
                                for (int sample = 0; sample < options.samples && !cancel.load(); ++sample) {
                                    const float sx = options.samples == 1 ? .5f : (sample % 2 + .5f) / 2,
                                                sy = options.samples == 1 ? .5f : (sample / 2 + .5f) / 2;
                                    const auto far =
                                        inverse * QVector4D((x + sx) / options.width * 2 - 1,
                                                            1 - (y + sy) / options.height * 2, 1, 1);
                                    const auto direction =
                                        (far.toVector3DAffine() - options.camera).normalized();
                                    color += render.color(options.camera, direction) / options.samples;
                                }
                                auto channel = [](float v) {
                                    return int(std::lround(std::clamp(v, 0.f, 1.f) * 255));
                                };
                                pixels[y * stride + x] =
                                    qRgb(channel(color.x()), channel(color.y()), channel(color.z()));
                            }
                        if (progress && !cancel.load()) {
                            // A 4096² render has 65536 tiles but only 100 distinct
                            // percentage updates. Avoid locking for duplicate values.
                            const int completed = ++done, percent = completed * 100 / total;
                            if (percent != (completed - 1) * 100 / total) {
                                std::lock_guard guard(lock);
                                if (percent > reported && !failed.load() && !cancel.load()) {
                                    reported = percent;
                                    progress(percent);
                                }
                            }
                        }
                    }
                    std::lock_guard guard(lock);
                    result.chunksBuilt += render.built;
                    result.rays += render.rays;
                    result.peakCacheBytes += render.peak;
                } catch (const std::exception &e) {
                    failed = true;
                    std::lock_guard guard(lock);
                    if (result.error.isEmpty())
                        result.error = QString::fromUtf8(e.what());
                }
            });
        threads.clear(); // Join before reading pixels or publishing completion.
        result.cancelled = cancel.load();
        if (result.cancelled || failed.load())
            result.image = {};
    } catch (const std::exception &e) {
        result.error = QString::fromUtf8(e.what());
        result.image = {};
    }
    result.milliseconds = elapsed.elapsed();
    return result;
}
} // namespace wb
