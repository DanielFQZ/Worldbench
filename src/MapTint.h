#pragma once
#include <QPointF>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace wb {
// Coverage of integer map columns, independent of the terrain mesh and camera.
// The first ceil(depth/step)+1 words index half-open slices of the same buffer.
// Each slice is a sorted list of (flags << 16) | x transitions, ending at zero.
class MapTint {
    struct Edge {
        QPoint a, b; // a.y() <= b.y()
        uint32_t shape;
        bool box;
    };
    struct Area {
        uint32_t mask;
        int minX, maxX;
        bool intersects(int originX, int width) const {
            return maxX >= originX && minX < int64_t(originX) + width;
        }
    };
    std::vector<Edge> edges;
    std::vector<Area> areas;

    static constexpr size_t MaxWords = 524288;
    static constexpr int64_t MaxVisits = 1048576;

    // Quantize the rational crossing only after testing its exact position.
    // Odd keys are integer columns. Even keys are gaps (including both sides
    // of the viewport). In a pair [a,b], emit [a/2, (b+1)/2).
    static uint32_t crossing(const Edge &e, int64_t z, int originX, int width) {
        const int64_t dz = int64_t(e.b.y()) - e.a.y();
        const int64_t x =
            (int64_t(e.a.x()) - originX) * (e.b.y() - z) + (int64_t(e.b.x()) - originX) * (z - e.a.y());
        if (x < 0)
            return 0;
        if (x >= width * dz)
            return 2 * width;
        return uint32_t(2 * (x / dz) + 1 + (x % dz != 0));
    }

    bool rasterize(int originX, int originZ, int width, int depth, int stride) {
        const int rows = (depth + stride - 1) / stride;
        std::vector<std::vector<const Edge *>> starts(rows);
        for (const auto &e : edges) {
            if (!areas[e.shape].intersects(originX, width))
                continue;
            const int64_t lo = std::max<int64_t>(0, int64_t(e.a.y()) - originZ);
            const int64_t hi = std::min<int64_t>(depth - 1, int64_t(e.b.y()) - originZ);
            if (lo <= hi && (lo + stride - 1) / stride <= hi / stride)
                starts[(lo + stride - 1) / stride].push_back(&e);
        }

        texels.resize(rows + 1);
        std::vector<const Edge *> live;
        std::vector<uint32_t> hits, events;
        auto span = [&](uint32_t shape, int first, int after) {
            if (first >= after)
                return;
            events.push_back((uint32_t(first) << 4) | areas[shape].mask);
            events.push_back((uint32_t(after) << 4) | areas[shape].mask | 8u);
        };
        int64_t repeatThrough = originZ;
        for (int row = 0; row < rows; ++row) {
            const int64_t z = int64_t(originZ) + row * stride;
            texels[row] = uint32_t(texels.size());
            // Between rectangle boundaries the entire row is unchanged. Store
            // the same transitions without re-sorting thousands of rectangles.
            if (row && z <= repeatThrough && starts[row].empty()) {
                const auto first = texels[row - 1], last = texels[row];
                if (last + (last - first) > MaxWords)
                    return false;
                texels.resize(last + (last - first));
                std::copy_n(texels.begin() + first, last - first, texels.begin() + last);
                continue;
            }
            repeatThrough = int64_t(originZ) + depth - 1;
            hits.clear();
            events.clear();
            live.insert(live.end(), starts[row].begin(), starts[row].end());
            size_t kept = 0;
            for (const Edge *e : live) {
                if (e->b.y() < z)
                    continue;
                live[kept++] = e;
                repeatThrough = e->box ? std::min<int64_t>(repeatThrough, e->b.y()) : z;
                if (!e->box && z < e->b.y()) {
                    // Half-open in Z so a shared vertex toggles parity once.
                    hits.push_back((e->shape << 16) | crossing(*e, z, originX, width));
                    continue;
                }
                // Rectangles and horizontal edges cover an inclusive span.
                // A local maximum on a non-horizontal edge still covers its tip.
                const int x = (e->box || e->a.y() == z) ? e->a.x() : e->b.x();
                const int64_t lo = std::min(x, e->b.x()), hi = std::max(x, e->b.x());
                if (lo <= int64_t(originX) + width - 1 && hi >= originX)
                    span(e->shape, int(std::max<int64_t>(0, lo - originX)),
                         int(std::min<int64_t>(width, hi - originX + 1)));
            }
            live.resize(kept);
            // Sort by shape first: two overlapping regions of the same kind
            // must union, not cancel each other by sharing an even-odd fill.
            std::sort(hits.begin(), hits.end());
            for (size_t i = 1; i < hits.size(); i += 2)
                span(hits[i] >> 16, int(hits[i - 1] & 65535) / 2, (int(hits[i] & 65535) + 1) / 2);

            std::sort(events.begin(), events.end());
            int counts[3]{};
            uint32_t previous = 0;
            for (size_t i = 0; i < events.size();) {
                const uint32_t x = events[i] >> 4;
                do {
                    const uint32_t event = events[i++];
                    const int change = event & 8 ? -1 : 1;
                    for (int b = 0; b < 3; ++b)
                        if (event & (1u << b))
                            counts[b] += change;
                } while (i < events.size() && (events[i] >> 4) == x);
                const uint32_t mask = (counts[0] ? 1u : 0u) | (counts[1] ? 2u : 0u) | (counts[2] ? 4u : 0u);
                if (mask == previous)
                    continue;
                if (texels.size() == MaxWords)
                    return false;
                texels.push_back((mask << 16) | x);
                previous = mask;
            }
        }
        texels[rows] = uint32_t(texels.size());
        if (texels.size() == size_t(rows + 1))
            texels.clear();
        return true;
    }

  public:
    int step = 0;
    std::vector<uint32_t> texels;

    void add(const std::vector<QPointF> &points, int flags) {
        // The scene limit is 4096 markers and 32768 vertices before expanding
        // two-point rectangles. Bound transient storage even for malformed input.
        if (!(flags & 7) || points.size() < 2 || points.size() > 257 || edges.size() + points.size() > 65536)
            return;
        Area area{uint32_t(flags & 7), 30000000, -30000000};
        for (const auto p : points) {
            if (!(std::abs(p.x()) <= 30000000 && std::abs(p.y()) <= 30000000))
                return;
            area.minX = std::min(area.minX, qRound(p.x()));
            area.maxX = std::max(area.maxX, qRound(p.x()));
        }
        const auto shape = uint32_t(areas.size());
        areas.push_back(area);
        const auto append = [&](QPoint a, QPoint b, bool box) {
            if (a.y() > b.y())
                std::swap(a, b);
            edges.push_back({a, b, shape, box});
        };
        if (points.size() == 2) {
            append(points[0].toPoint(), points[1].toPoint(), true);
            return;
        }
        if (points.size() == 4) {
            const auto a = points[0].toPoint(), b = points[1].toPoint();
            const auto c = points[2].toPoint(), d = points[3].toPoint();
            if ((a.y() == b.y() && b.x() == c.x() && c.y() == d.y() && d.x() == a.x()) ||
                (a.x() == b.x() && b.y() == c.y() && c.x() == d.x() && d.y() == a.y())) {
                append(a, c, true);
                return;
            }
        }
        auto a = points.back().toPoint();
        for (const auto p : points) {
            const auto b = p.toPoint();
            append(a, b, false);
            a = b;
        }
    }

    void build(int originX, int originZ, int width, int depth) {
        step = 0;
        texels.clear();
        if (width < 1 || width > 16384 || depth < 1 || depth > 16384)
            return;
        int64_t visits = 0;
        bool boxesOnly = true;
        std::vector<unsigned char> changes(depth + 1);
        for (const auto &e : edges) {
            if (!areas[e.shape].intersects(originX, width))
                continue;
            const int64_t lo = std::max<int64_t>(0, int64_t(e.a.y()) - originZ);
            const int64_t hi = std::min<int64_t>(depth - 1, int64_t(e.b.y()) - originZ);
            if (lo > hi)
                continue;
            visits += hi - lo + 1;
            boxesOnly &= e.box;
            changes[lo] = changes[hi + 1] = 1;
        }
        if (!visits)
            return;
        // Repeated rows are copied; many overlapping rectangular districts
        // can still be exact when only a few rows have distinct boundaries.
        if (boxesOnly && visits > MaxVisits &&
            int64_t(edges.size()) * std::count(changes.begin(), changes.end(), 1) <= MaxVisits)
            visits = MaxVisits;
        // Only decimate Z for exceptionally dense maps. Keep X exact even
        // on the coarsest tier, and never allocate a width*depth bitmap.
        int stride = 1;
        while (visits > MaxVisits * stride)
            stride *= 2;
        // Even a completely alternating single row has at most width+1 transitions.
        while (!rasterize(originX, originZ, width, depth, stride))
            stride *= 2;
        if (!texels.empty())
            step = stride;
    }
};
} // namespace wb
