#include "World.h"
#include <algorithm>
#include <cmath>
namespace wb {
namespace {
// Independent 2D gradient noise implementation: seeded integer lattice,
// quintic interpolation, and normalized multi-octave accumulation.
uint32_t latticeHash(int x, int z, uint32_t seed) {
    uint32_t h = uint32_t(x) * 0x8da6b343u ^ uint32_t(z) * 0xd8163841u ^ seed * 0xcb1ab31fu;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    return h ^ (h >> 16);
}
double perlin(double x, double z, uint32_t seed) {
    const int ix = int(std::floor(x)), iz = int(std::floor(z));
    const double fx = x - ix, fz = z - iz;
    auto fade = [](double t) { return t * t * t * (t * (t * 6 - 15) + 10); };
    auto gradient = [&](int dx, int dz) {
        const double a = fx - dx, b = fz - dz;
        constexpr double d = .7071067811865475244;
        switch (latticeHash(ix + dx, iz + dz, seed) & 7u) {
        case 0:
            return a;
        case 1:
            return -a;
        case 2:
            return b;
        case 3:
            return -b;
        case 4:
            return (a + b) * d;
        case 5:
            return (a - b) * d;
        case 6:
            return (-a + b) * d;
        default:
            return (-a - b) * d;
        }
    };
    return std::lerp(std::lerp(gradient(0, 0), gradient(1, 0), fade(fx)),
                     std::lerp(gradient(0, 1), gradient(1, 1), fade(fx)), fade(fz));
}
double hills(double x, double z, int seed) {
    double sum = 0, weight = 1, total = 0;
    x = x / 96.0 + .317;
    z = z / 96.0 - .719;
    for (uint32_t octave = 0; octave < 4; ++octave) {
        sum += weight * perlin(x, z, uint32_t(seed) + octave * 0x9e3779b9u);
        total += weight;
        weight *= .5;
        const double nx = (x * .8 - z * .6) * 2.03 + 17.13;
        z = (x * .6 + z * .8) * 2.03 - 9.71;
        x = nx;
    }
    return std::clamp(sum * 2.0 / total, -1.0, 1.0);
}
} // namespace
void HeightField::configure(const WorldOptions &o, int x, int z) {
    width = o.width;
    depth = o.depth ? o.depth : o.width;
    originX = x;
    originZ = z;
    seed = o.seed;
    baseHeight = o.baseHeight;
    variation = o.variation;
    flat = o.flat;
    generator = o.generator;
    dense.reset();
    instances.clear();
    layers = {SculptLayer{}};
    activeLayer = "terrain-base-1";
    activeTarget = "terrain-foundation";
    foundation.reset();
    soloTarget.clear();
}
int16_t HeightField::rawBase(int i) const {
    const double x = i % width + originX, z = i / width + originZ, phase = (seed % 997) * .009;
    double value = baseHeight;
    if (dense)
        value = (*dense)[i];
    else if (!flat && variation) {
        const double noise = generator == 1 ? hills(x, z, seed)
                                            : .55 * std::sin(x * .045 + phase) * std::cos(z * .05 - phase) +
                                                  .3 * std::cos(x * .09 + z * .04 + phase) +
                                                  .15 * std::sin(z * .13 - phase);
        value = std::clamp(int(std::lround(baseHeight + variation * noise)), -63, 318);
    }
    return int16_t(std::clamp(int(std::lround(value)), -63, 318));
}
int16_t HeightField::base(int i) const {
    const int x = i % width + originX, z = i / width + originZ;
    double value = rawBase(i) + (foundation ? foundation->heights.get(i) : 0);
    if (!soloTarget.isEmpty() && soloTarget != "terrain-foundation")
        value = -63;
    for (const auto &instance : instances)
        if (!instance.libraryOnly && (soloTarget.isEmpty() || soloTarget == instance.id)) {
            if (soloTarget == instance.id) {
                double surface, u, v, alpha;
                if (instance.surface(x, z, surface, u, v, alpha))
                    value = surface;
            } else
                value = instance.apply(value, x, z);
        }
    return int16_t(std::clamp(int(std::lround(value)), -63, 318));
}
int HeightField::layerIndex(const QString &id) const {
    for (size_t n = 0; n < layers.size(); ++n)
        if (layers[n].id == id)
            return int(n);
    return -1;
}
int HeightField::delta(int i) const {
    return changes().get(i);
}
int16_t HeightField::operator[](int i) const {
    int value = base(i);
    for (const auto &layer : layers)
        if (layer.enabled && (soloTarget.isEmpty() || soloTarget == layer.id)) {
            value += layer.deltas->get(i);
        }
    return int16_t(std::clamp(value, -63, 318));
}
void HeightField::restoreDelta(const QString &id, int i, int value) {
    const int n = layerIndex(id);
    if (n < 0)
        return;
    auto &edits = layers[n].deltas;
    if (edits.use_count() != 1)
        edits = std::make_shared<HeightDeltas>(*edits);
    edits->set(i, value);
}
void HeightField::set(int i, int v) {
    const int n = layerIndex(activeLayer);
    if (n < 0 || !layers[n].enabled || (*this)[i] == v)
        return;
    int other = base(i);
    for (const auto &l : layers)
        if (l.enabled && l.id != activeLayer) {
            other += l.deltas->get(i);
        }
    restoreDelta(activeLayer, i, std::clamp(v - other, -1000000, 1000000));
}
void HeightField::fill(int v) {
    dense.reset();
    instances.clear();
    foundation.reset();
    soloTarget.clear();
    flat = true;
    baseHeight = v;
    variation = 0;
    layers = {SculptLayer{}};
    activeLayer = "terrain-base-1";
}
void HeightField::restore(int i, int value, bool overridden) {
    // Legacy v3/v4 absolute heights migrate to deltas preserving their current appearance.
    restoreDelta(activeLayer, i, overridden ? value - base(i) : 0);
}
void HeightField::assign(std::vector<int16_t> v) {
    dense = std::make_shared<const std::vector<int16_t>>(std::move(v));
    layers = {SculptLayer{}};
    activeLayer = "terrain-base-1";
}
bool HeightField::operator==(const HeightField &o) const {
    if (width != o.width || depth != o.depth)
        return false;
    const bool sameBase = dense || o.dense
                              ? dense == o.dense || (dense && o.dense && *dense == *o.dense)
                              : originX == o.originX && originZ == o.originZ && seed == o.seed &&
                                    baseHeight == o.baseHeight && variation == o.variation &&
                                    flat == o.flat && (flat || !variation || generator == o.generator);
    if (sameBase && instances == o.instances && soloTarget == o.soloTarget &&
        (foundation == o.foundation || (foundation && o.foundation && *foundation == *o.foundation)))
        return layers == o.layers;
    for (int i = 0; i < int(size()); ++i)
        if ((*this)[i] != o[i])
            return false;
    return true;
}
} // namespace wb
