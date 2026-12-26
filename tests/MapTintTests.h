#pragma once
#include "MapTint.h"
#include "core/MapMarkerData.h"

// Decode the same row offsets and rightmost start <= x as the fragment shader.
static void checkMapTint() {
    using wb::MapTint;
    const auto sample = [](const MapTint &tint, int x, int z) {
        if (!tint.step)
            return 0u;
        const int row = z / tint.step;
        const auto first = tint.texels.begin() + tint.texels[row];
        const auto last = tint.texels.begin() + tint.texels[row + 1];
        const auto it = std::upper_bound(first, last, uint32_t(x),
                                         [](uint32_t x, uint32_t word) { return x < (word & 65535); });
        return it == first ? 0u : (*(it - 1) >> 16);
    };
    const auto verify = [](const MapTint &tint, int width, int depth) {
        check(tint.texels.size() <= 524288, "tint stays inside one texture half");
        if (!tint.step) {
            check(tint.texels.empty(), "empty map tint requires no upload");
            return;
        }
        const auto rows = uint32_t((depth + tint.step - 1) / tint.step);
        check(tint.texels.size() > rows + 1 && tint.texels.front() == rows + 1 &&
                  tint.texels[rows] == tint.texels.size(),
              "map tint row table includes sentinel");
        for (uint32_t r = 0; r < rows; ++r) {
            const auto start = tint.texels[r], end = tint.texels[r + 1];
            check(start <= end && end <= tint.texels.size(), "tint row range inside texture");
            int lastX = -1;
            uint32_t previous = 0;
            for (auto i = start; i < end; ++i) {
                const int x = int(tint.texels[i] & 65535);
                const auto mask = tint.texels[i] >> 16;
                if (!(x > lastX && x <= width && mask <= 7 && mask != previous))
                    check(false, "one transition per X and no redundant coverage change");
                lastX = x;
                previous = mask;
            }
            check(previous == 0, "tint resets at the right edge");
        }
    };

    MapTint tint;
    tint.build(-4, -5, 18, 23);
    verify(tint, 18, 23);
    std::vector<std::pair<wb::mapdata::Shape, uint32_t>> reference;
    const auto add = [&](std::vector<QPointF> points, uint32_t mask) {
        tint.add(points, int(mask));
        wb::mapdata::Shape shape;
        for (const auto p : points) {
            shape.points.push_back(p.toPoint());
            shape.bounds |= QRect(p.toPoint(), QSize(1, 1));
        }
        reference.emplace_back(std::move(shape), mask);
    };
    const auto compare = [&](int x, int z, int width, int depth) {
        tint.build(x, z, width, depth);
        verify(tint, width, depth);
        check(tint.step <= 1, "ordinary map tint retains block accuracy");
        for (int j = 0; j < depth; ++j)
            for (int i = 0; i < width; ++i) {
                uint32_t expected = 0;
                for (const auto &[shape, flags] : reference)
                    if (shape.contains(x + i, z + j))
                        expected |= flags;
                check(expected == sample(tint, i, j), "map tint matches inclusive world marker containment");
            }
    };

    // A concave notch, horizontal runs, acute vertices, negative slopes and
    // partially clipped overlaps. Verify each addition before another can hide it.
    add({{-11, 5}, {-11, -7}, {6, -9}, {12, 5}, {3, 5}, {3, -2}, {-4, -2}, {-4, 5}}, 1);
    compare(-16, -13, 33, 29);
    add({{-13, 8}, {7, -11}, {-5, 11}}, 1);
    add({{9, 9}, {-6, -6}}, 2);
    add({{4, 4}, {-5, 4}, {-5, 10}, {4, 10}}, 4);
    add({{-6, 0}, {-6, 11}}, 4);
    compare(-16, -13, 33, 29);
    compare(-3, -6, 7, 9);
    compare(30000, -40000, 12, 12);
    add({{-29999984, -29999984}, {29999984, 29999983}, {29999984, -29999983}}, 4);
    compare(-15, -16, 33, 35);
    compare(29999971, 29999968, 24, 23);
    compare(-30000000, -30000000, 32, 32);

    MapTint repeated;
    for (int n = 0; n < 4096; ++n)
        repeated.add({{-29999984, -29999984}, {29999984, 29999984}}, 1 << (n % 3));
    repeated.build(0, 0, 16384, 16384);
    check(repeated.step == 1 && repeated.texels.size() == 16384 * 3 + 1 &&
              sample(repeated, 16383, 16383) == 7,
          "repeated rows stay exact despite overlapping rectangles");

    MapTint stripes;
    for (int n = 0; n < 4096; ++n)
        stripes.add({QPointF(n * 4, -29999984), QPointF(n * 4 + 1, 29999984)}, 1 << (n % 3));
    stripes.build(0, -8192, 16384, 16383);
    verify(stripes, 16384, 16383);
    check(stripes.step > 1 && !(stripes.step & (stripes.step - 1)),
          "dense marker rows use bounded dyadic steps");
    check(sample(stripes, 1, 0) == 1 && sample(stripes, 2, 1) == 0 && sample(stripes, 4, 16382) == 2 &&
              sample(stripes, 16381, 16382) == 1 && sample(stripes, 16383, 16382) == 0,
          "degraded Z sampling preserves exact X and covers the final partial row");
    stripes.add({{-5, 7}, {-2, 7}}, 2);
    stripes.build(-1000, 0, 1000, 16384);
    check(stripes.step == 1 && sample(stripes, 998, 7) == 2 && sample(stripes, 998, 8) == 0,
          "offscreen rectangles do not reduce accuracy for a single row");
    stripes.build(0, 0, 16385, 1);
    check(!stripes.step && stripes.texels.empty(), "invalid extent clears previous map coverage");
}
