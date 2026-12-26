#include "StructureModel.h"
#include <algorithm>
#include <cmath>
#include <set>

namespace wb {
ShapeSurface shapeSurface(const StructurePart &p) {
    ShapeSurface m;
    const auto s = p.shapeSize;
    const float pi = 3.14159265358979323846f;
    auto ring = [&](int n, float y, float r, float phase = 0.f) {
        const int start = int(m.vertices.size());
        for (int i = 0; i < n; ++i) {
            float a = phase + 2 * pi * i / n;
            m.vertices.push_back(
                {s.x() * (.5f + r * std::cos(a) * .5f), y, s.z() * (.5f + r * std::sin(a) * .5f)});
        }
        return start;
    };
    auto cap = [&](int start, int n) {
        std::vector<int> f;
        f.reserve(n);
        for (int i = 0; i < n; ++i)
            f.push_back(start + i);
        m.faces.push_back(std::move(f));
    };
    auto bridge = [&](int a, int b, int n) {
        for (int i = 0; i < n; ++i)
            m.faces.push_back({a + i, a + (i + 1) % n, b + (i + 1) % n, b + i});
    };
    if (p.shape == "cone" || p.shape == "pyramid" || p.shape == "polygon" || p.shape == "cylinder") {
        int n = p.shape == "cone" || p.shape == "cylinder" ? 32 : std::clamp(p.shapeSides, 3, 32);
        const bool square = p.shape == "pyramid" && n == 4;
        const float radius = square ? std::sqrt(2.f) : 1.f;
        int bottom = ring(n, 0, radius, square ? pi / 4 : 0);
        cap(bottom, n);
        if (p.shape == "cone" || p.shape == "pyramid") {
            int top = int(m.vertices.size());
            m.vertices.push_back({s.x() / 2, s.y(), s.z() / 2});
            for (int i = 0; i < n; ++i)
                m.faces.push_back({i, (i + 1) % n, top});
        } else {
            int top = ring(n, s.y(), 1);
            cap(top, n);
            bridge(bottom, top, n);
        }
    } else if (p.shape == "ellipsoid" || p.shape == "dome") {
        constexpr int n = 20, layers = 8;
        bool dome = p.shape == "dome";
        // Pole caps avoid degenerate duplicated vertices.
        m.vertices.push_back({s.x() / 2, dome ? s.y() : 0, s.z() / 2});
        for (int j = 1; j < layers; ++j) {
            float angle = (dome ? pi / 2 : pi) * j / layers;
            float y = dome ? s.y() * std::cos(angle) : s.y() * (1 - std::cos(angle)) / 2;
            int start = ring(n, y, std::sin(angle));
            if (j == 1)
                for (int i = 0; i < n; ++i)
                    m.faces.push_back({0, start + i, start + (i + 1) % n});
            else
                bridge(start - n, start, n);
        }
        if (dome) {
            int last = ring(n, 0, 1);
            bridge(last - n, last, n);
            cap(last, n);
        } else {
            int top = int(m.vertices.size());
            m.vertices.push_back({s.x() / 2, s.y(), s.z() / 2});
            for (int i = 0; i < n; ++i)
                m.faces.push_back({top, top - n + i, top - n + (i + 1) % n});
        }
    } else {
        // Extrude a cross-section; stairs have explicit treads while slope has one inclined face.
        std::vector<QVector3D> section;
        if (p.shape == "slope")
            section = {{0, 0, 0}, {0, 0, s.z()}, {0, s.y(), s.z()}};
        else if (p.shape == "stairs") {
            section = {{0, 0, 0}, {0, 0, s.z()}, {0, s.y(), s.z()}};
            int steps = std::max(1, int(std::ceil(s.z() / std::max(1, p.shapeStepDepth))));
            for (int i = steps - 1; i >= 0; --i) {
                float z = std::min(s.z(), float(i * p.shapeStepDepth));
                section.push_back({0, s.y() * (i + 1) / steps, z});
                if (i)
                    section.push_back({0, s.y() * i / steps, z});
            }
        } else if (p.shape == "verticalSlope") {
            m.vertices = {{0, 0, 0},     {s.x(), 0, s.z()},     {0, 0, s.z()},
                          {0, s.y(), 0}, {s.x(), s.y(), s.z()}, {0, s.y(), s.z()}};
            m.faces = {{0, 1, 2}, {3, 4, 5}, {0, 1, 4, 3}, {1, 2, 5, 4}, {2, 0, 3, 5}};
        } else
            section = {{0, 0, 0}, {0, 0, s.z()}, {0, s.y(), s.z()}, {0, s.y(), 0}};
        if (!section.empty()) {
            int n = int(section.size());
            m.vertices = section;
            for (auto v : section) {
                v.setX(s.x());
                m.vertices.push_back(v);
            }
            cap(0, n);
            cap(n, n);
            bridge(0, n, n);
        }
    }
    for (auto &v : m.vertices)
        for (int k = 0; k < 3; ++k)
            if (std::abs(v[k] - std::round(v[k])) < .00001f)
                v[k] = std::round(v[k]);
    if (p.shapeVertices.size() == m.vertices.size())
        m.vertices = p.shapeVertices;
    return m;
}
std::vector<std::pair<int, int>> shapeEdges(const ShapeSurface &m) {
    std::set<std::pair<int, int>> unique;
    for (const auto &f : m.faces)
        for (size_t i = 0; i < f.size(); ++i) {
            int a = f[i], b = f[(i + 1) % f.size()];
            if (a > b)
                std::swap(a, b);
            unique.insert({a, b});
        }
    return {unique.begin(), unique.end()};
}
bool regenerateShape(StructurePart &part, QString &error) {
    snapShapeDimensions(part);
    if (part.shapeStepDepth < 1 || part.shapeStepDepth > 128 || part.shapeVertices.size() > 4096 ||
        (part.shapeHollow && part.shapeFrame)) {
        error = "形状模式或台阶参数无效";
        return false;
    }
    if (!part.shapeVertices.empty()) {
        auto upright = part;
        upright.shapeVertices.clear();
        auto reflected = shapeSurface(upright).vertices;
        for (auto &v : reflected)
            v.setY(part.shapeSize.y() - v.y());
        if (part.shapeVertices == reflected) {
            // A downward primitive is an exact voxel reflection, not a slower
            // polyhedral approximation of cylinders, domes or stair treads.
            if (!regenerateShape(upright, error))
                return false;
            SharedValues<StructureBlock> blocks;
            for (auto b : upright.blocks) {
                b.y = int(part.shapeSize.y()) - 1 - b.y;
                blocks.push_back(b);
            }
            part.blocks = std::move(blocks);
            return true;
        }
    }
    StructurePart generated;
    if (!shapePart(part.shape, part.shapeSize, part.blocks.empty() ? "minecraft:stone" : part.blocks[0].state,
                   part.shapeHollow, part.shapeThickness, generated, error, part.shapeSides))
        return false;
    // Undeformed primitives retain their exact analytic voxelization.
    if (part.shapeVertices.empty() && !part.shapeFrame && part.shape != "stairs") {
        part.blocks = generated.blocks;
        part.shapeSize = generated.shapeSize;
        return true;
    }
    if (part.shapeVertices.empty() && !part.shapeFrame && part.shape == "stairs") {
        const auto s = part.shapeSize;
        int steps = std::max(1, int(std::ceil(s.z() / part.shapeStepDepth)));
        auto inside = [&](int x, int y, int z) {
            return x >= 0 && x < s.x() && y >= 0 && z >= 0 && z < s.z() &&
                   y + .5 <= s.y() * std::min(steps, z / part.shapeStepDepth + 1) / steps;
        };
        SharedValues<StructureBlock> blocks;
        int r = part.shapeThickness;
        const auto state = part.blocks.empty() ? QString("minecraft:stone") : part.blocks[0].state;
        for (int y = 0; y < s.y(); ++y)
            for (int z = 0; z < s.z(); ++z)
                for (int x = 0; x < s.x(); ++x)
                    if (inside(x, y, z) &&
                        (!part.shapeHollow || !inside(x - r, y, z) || !inside(x + r, y, z) ||
                         !inside(x, y - r, z) || !inside(x, y + r, z) || !inside(x, y, z - r) ||
                         !inside(x, y, z + r)))
                        blocks.push_back({x, y, z, state});
        part.blocks = std::move(blocks);
        return true;
    }
    auto recipe = part;
    recipe.shapeVertices.clear();
    auto mesh = shapeSurface(recipe);
    if (mesh.vertices.empty() ||
        (!part.shapeVertices.empty() && part.shapeVertices.size() != mesh.vertices.size())) {
        error = "形状控制点数量不匹配";
        return false;
    }
    if (!part.shapeVertices.empty())
        mesh.vertices = part.shapeVertices;
    QVector3D lo(1e9, 1e9, 1e9), hi(-1e9, -1e9, -1e9);
    for (auto v : mesh.vertices)
        for (int k = 0; k < 3; ++k) {
            if (!std::isfinite(v[k]) || std::abs(v[k]) > 4096) {
                error = "形状顶点超出范围";
                return false;
            }
            lo[k] = std::min(lo[k], float(std::floor(v[k])));
            hi[k] = std::max(hi[k], float(std::ceil(v[k])));
        }
    auto extent = hi - lo;
    if (extent.x() < 1 || extent.y() < 1 || extent.z() < 1 ||
        double(extent.x()) * extent.y() * extent.z() > ModelBlockLimit) {
        error = "形状退化或超出单次200万格预算";
        return false;
    }
    const int nx = int(extent.x()), ny = int(extent.y()), nz = int(extent.z());
    if (!part.shapeFrame && double(mesh.vertices.size()) * ny * nz > 50000000) {
        error = "复杂形状计算量超出预算，请拆分为较小部件";
        return false;
    }
    std::vector<uint8_t> filled(size_t(nx) * ny * nz);
    auto index = [&](int x, int y, int z) { return (size_t(y) * nz + z) * nx + x; };
    if (part.shapeFrame) {
        int r = std::clamp(part.shapeThickness, 1, 128);
        for (auto [a, b] : shapeEdges(mesh)) {
            auto first = mesh.vertices[a], last = mesh.vertices[b];
            int steps = std::max(1, int(std::ceil((last - first).length() * 3)));
            for (int t = 0; t <= steps; ++t) {
                auto p = first + (last - first) * (float(t) / steps) - lo;
                int x = std::clamp(int(std::floor(p.x())), 0, nx - 1),
                    y = std::clamp(int(std::floor(p.y())), 0, ny - 1),
                    z = std::clamp(int(std::floor(p.z())), 0, nz - 1);
                filled[index(x, y, z)] = 1;
            }
        }
        // Separable box dilation bounds thick frames to O(voxel budget), rather
        // than multiplying every edge sample by thickness cubed.
        if (r > 1)
            for (int axis = 0; axis < 3; ++axis) {
                auto source = filled;
                int dims[3] = {nx, ny, nz};
                int u = (axis + 1) % 3, v = (axis + 2) % 3;
                for (int a = 0; a < dims[u]; ++a)
                    for (int b = 0; b < dims[v]; ++b) {
                        std::vector<int> prefix(size_t(dims[axis]) + 1);
                        int xyz[3] = {};
                        xyz[u] = a;
                        xyz[v] = b;
                        for (int t = 0; t < dims[axis]; ++t) {
                            xyz[axis] = t;
                            prefix[t + 1] = prefix[t] + source[index(xyz[0], xyz[1], xyz[2])];
                        }
                        for (int t = 0; t < dims[axis]; ++t) {
                            xyz[axis] = t;
                            filled[index(xyz[0], xyz[1], xyz[2])] =
                                prefix[std::min(dims[axis], t + (r - 1) / 2 + 1)] >
                                prefix[std::max(0, t - r / 2)];
                        }
                    }
            }
    } else {
        // Intersect horizontal scanlines with triangulated surface. Odd/even fill
        // handles independently moved corners and concave polygon contours.
        for (int y = 0; y < ny; ++y)
            for (int z = 0; z < nz; ++z) {
                double py = lo.y() + y + .500013, pz = lo.z() + z + .500029;
                std::vector<double> hits;
                for (const auto &f : mesh.faces)
                    for (size_t i = 1; i + 1 < f.size(); ++i) {
                        auto a = mesh.vertices[f[0]], b = mesh.vertices[f[i]], c = mesh.vertices[f[i + 1]];
                        double det = (b.y() - a.y()) * (c.z() - a.z()) - (b.z() - a.z()) * (c.y() - a.y());
                        if (std::abs(det) < 1e-9)
                            continue;
                        double u = ((py - a.y()) * (c.z() - a.z()) - (pz - a.z()) * (c.y() - a.y())) / det;
                        double v = ((b.y() - a.y()) * (pz - a.z()) - (b.z() - a.z()) * (py - a.y())) / det;
                        if (u >= 0 && v >= 0 && u + v <= 1)
                            hits.push_back(a.x() + u * (b.x() - a.x()) + v * (c.x() - a.x()));
                    }
                std::sort(hits.begin(), hits.end());
                hits.erase(std::unique(hits.begin(), hits.end(),
                                       [](double a, double b) { return std::abs(a - b) < 1e-6; }),
                           hits.end());
                for (size_t i = 0; i + 1 < hits.size(); i += 2)
                    for (int x = std::max(0, int(std::ceil(hits[i] - lo.x() - .5)));
                         x < nx && lo.x() + x + .5 <= hits[i + 1]; ++x)
                        filled[index(x, y, z)] = 1;
            }
    }
    auto inside = [&](int x, int y, int z) {
        return x >= 0 && x < nx && y >= 0 && y < ny && z >= 0 && z < nz && filled[index(x, y, z)];
    };
    SharedValues<StructureBlock> blocks;
    auto state = generated.blocks.empty() ? QString("minecraft:stone") : generated.blocks[0].state;
    int r = part.shapeThickness;
    for (int y = 0; y < ny; ++y)
        for (int z = 0; z < nz; ++z)
            for (int x = 0; x < nx; ++x) {
                if (!inside(x, y, z))
                    continue;
                if (part.shapeHollow && !part.shapeFrame && inside(x - r, y, z) && inside(x + r, y, z) &&
                    inside(x, y - r, z) && inside(x, y + r, z) && inside(x, y, z - r) && inside(x, y, z + r))
                    continue;
                blocks.push_back({x + int(lo.x()), y + int(lo.y()), z + int(lo.z()), state});
            }
    if (blocks.empty()) {
        error = "当前形状未覆盖任何方块，请扩大尺寸";
        return false;
    }
    part.blocks = std::move(blocks);
    return true;
}

void snapShapeDimensions(StructurePart &p) {
    if (p.shape == "stairs") {
        int step = std::clamp(p.shapeStepDepth, 1, 128);
        int n = std::max(1, int(std::round(p.shapeSize.z() / step)));
        p.shapeSize.setZ(n * step);
        p.shapeSize.setY(n * std::max(1, int(std::round(p.shapeSize.y() / n))));
    }
}
std::vector<ShapeControl> shapeControls(const StructurePart &p) {
    std::vector<ShapeControl> out;
    auto mesh = shapeSurface(p);
    auto s = p.shapeSize;
    auto regular = p;
    regular.shapeVertices.clear();
    auto canonical = shapeSurface(regular);
    auto add = [&](QString key, QString action, QVector3D point, int axis, int axes,
                   std::vector<int> indices = {}) {
        out.push_back({key, action, point, axis, axes, indices});
    };
    auto vertex = [&](int i, int axes = 7, std::vector<int> indices = std::vector<int>{}) {
        if (indices.empty())
            indices = {i};
        add("v" + QString::number(i), "vertices", mesh.vertices[i], -1, axes, indices);
    };
    auto size = [&](int axis) {
        auto point = s * .5f;
        point[axis] = s[axis];
        if (p.shape != "ellipsoid" && axis != 1)
            point.setY(p.shape == "cylinder" ? mesh.vertices.front().y() : 0);
        add("size" + QString::number(axis), "size", point, axis, 1 << axis);
    };
    auto top = [&](QString action, int axes = 7) {
        QVector3D point(s.x() / 2, s.y(), s.z() / 2);
        std::vector<int> indices;
        for (int i = 0; i < int(mesh.vertices.size()); ++i)
            if (std::abs(canonical.vertices[i].y() - s.y()) < .001f)
                indices.push_back(i);
        if (!indices.empty()) {
            point = {};
            for (int i : indices)
                point += mesh.vertices[i];
            point /= float(indices.size());
        }
        add("top", action, point, 1, axes, indices);
    };
    if (p.shape == "cuboid" || p.shape == "floor" || p.shape == "block") {
        for (int k = 0; k < 3; ++k)
            if (p.shape != "floor" || k != 1)
                for (int side = 0; side < 2; ++side) {
                    auto point = s * .5f;
                    point[k] = side ? s[k] : 0;
                    add(QString("f%1%2").arg(k).arg(side), side ? "max" : "min", point, k, 1 << k);
                }
    } else if (p.shape == "polygon") {
        for (int i = 0; i < int(mesh.vertices.size()); ++i)
            vertex(i);
    } else if (p.shape == "pyramid") {
        for (int i = 0; i < int(mesh.vertices.size()); ++i)
            vertex(i);
    } else if (p.shape == "cone") {
        size(0);
        size(2);
        vertex(int(mesh.vertices.size()) - 1);
    } else if (p.shape == "cylinder") {
        size(0);
        size(2);
        top("vertices");
    } else if (p.shape == "ellipsoid") {
        size(0);
        size(1);
        size(2);
    } else if (p.shape == "slope") {
        size(0);
        size(2);
        top("height", 2);
    } else if (p.shape == "verticalSlope") {
        for (int i = 0; i < 3; ++i)
            vertex(i, 5, {i, i + 3});
        top("height", 2);
    } else if (p.shape == "stairs") {
        top("height", 2);
    } else if (p.shape == "dome") {
        size(0);
        size(2);
        top("domeTop");
    } else if (p.shape == "wall") {
        for (int k = 0; k < 2; ++k) {
            std::vector<int> ids;
            QVector3D center;
            for (int i = k * 4; i < k * 4 + 4; ++i) {
                ids.push_back(i);
                center += mesh.vertices[i];
            }
            center /= 4;
            center.setY(0);
            add("end" + QString::number(k), "vertices", center, -1, 5, ids);
        }
        top("height", 2);
    }
    return out;
}
bool normalizeShapeScale(StructurePart &part, QString &error) {
    if (part.shape.isEmpty()) return true;
    QVector3D factor(std::abs(part.scale.x()), std::abs(part.scale.y()), std::abs(part.scale.z()));
    if (factor == QVector3D(1, 1, 1)) return true;
    for (int k = 0; k < 3; ++k)
        if (factor[k] <= 0 || !std::isfinite(factor[k]) ||
            std::round(part.shapeSize[k] * factor[k]) > (k == 1 ? 384 : 512)) {
            error = "形状缩放后超出尺寸范围";
            return false;
        }
    auto p = part;
    const auto pivot = partPivot(p);
    for (int k=0; k<3; ++k)
        p.shapeSize[k] = std::round(p.shapeSize[k] * factor[k]);
    for (auto &v : p.shapeVertices) v *= factor;
    p.pivot = pivot * factor;
    p.customPivot = true;
    p.scale /= factor;
    if (!regenerateShape(p, error)) return false;
    part = std::move(p);
    return true;
}
StructurePart moveShapeControl(const StructurePart &source, const ShapeControl &c, QVector3D d, bool proportional) {
    // Constrain diameters in local coordinates, including rotated parts.
    if (proportional && c.action == "size" &&
        (source.shape == "ellipsoid" || ((c.axis == 0 || c.axis == 2) &&
         (source.shape == "cylinder" || source.shape == "cone" || source.shape == "dome")))) {
        const bool sphere = source.shape == "ellipsoid";
        const float diameter = std::clamp(std::round(source.shapeSize[c.axis] + d[c.axis]),
                                          1.f, sphere ? 384.f : 512.f);
        auto result = source;
        for (int axis = 0; axis < 3; ++axis) {
            if ((!sphere && axis == 1) || result.shapeSize[axis] == diameter)
                continue;
            auto linked = c;
            linked.axis = axis;
            QVector3D delta;
            delta[axis] = diameter - result.shapeSize[axis];
            result = moveShapeControl(result, linked, delta);
        }
        return result;
    }
    auto p = source;
    auto mesh = shapeSurface(p);
    auto s = p.shapeSize;
    if (p.shape == "cylinder" && c.action == "vertices" && !c.indices.empty()) {
        const float oldHeight = mesh.vertices[c.indices.front()].y();
        const float base = mesh.vertices.front().y();
        if (oldHeight < base) {
            const float h = std::clamp(std::round(base - oldHeight - d.y()), 1.f, 384.f);
            QVector3D shift(0, base - h, 0);
            p.position += partMatrix(p).mapVector(shift);
            p.shapeSize.setY(h);
            for (auto &v : mesh.vertices)
                v -= shift;
            d.setY(base - h - oldHeight);
        } else if (oldHeight > 0) {
            const float h = std::clamp(std::round(oldHeight + d.y()), 1.f, 384.f);
            d.setY(h - oldHeight);
            p.shapeSize.setY(h);
            if (p.shapeVertices.empty() && d.x() == 0 && d.z() == 0)
                return p;
        }
    }
    if (c.action == "size" || c.action == "height" || c.action == "min" || c.action == "max") {
        int k = c.action == "height" ? 1 : c.axis;
        float n = std::clamp(s[k] + (c.action == "min" ? -d[k] : d[k]), 1.f, k == 1 ? 384.f : 512.f);
        if (c.action == "min") {
            QVector3D shift;
            shift[k] = s[k] - n;
            p.position += partMatrix(p).mapVector(shift);
        }
        p.shapeSize[k] = std::round(n);
        snapShapeDimensions(p);
        if (p.shape == "cylinder" && p.shapeVertices.empty())
            return p;
        if ((p.shape == "cone" || p.shape == "cylinder" || p.shape == "dome") && k != 1) {
            auto old = mesh.vertices;
            int count = int(old.size());
            QVector3D topCenter;
            if (p.shape == "cone")
                topCenter = old.back();
            else if (p.shape == "dome")
                topCenter = old[0];
            else {
                for (int i = count / 2; i < count; ++i)
                    topCenter += old[i];
                topCenter /= float(count / 2);
            }
            float ratio = p.shapeSize[k] / s[k];
            for (int i = 0; i < count; ++i) {
                float t = p.shape == "cylinder" ? (i >= count / 2 ? 1.f : 0.f)
                          : p.shape == "cone"   ? (i == count - 1 ? 1.f : 0.f)
                                                : std::clamp(old[i].y() / s.y(), 0.f, 1.f);
                mesh.vertices[i][k] = old[i][k] * ratio +
                    (p.shape == "cylinder" ? topCenter[k] - s[k] * .5f : topCenter[k]) * t * (1 - ratio);
            }
            p.shapeVertices = mesh.vertices;
        } else if (!p.shapeVertices.empty())
            for (auto &v : p.shapeVertices)
                for (int axis = 0; axis < 3; ++axis)
                    v[axis] *= p.shapeSize[axis] / s[axis];
    } else if (c.action == "domeTop") {
        float h = std::max(1.f, s.y() + d.y());
        for (auto &v : mesh.vertices) {
            float t = v.y() / s.y();
            v += QVector3D(d.x() * t, 0, d.z() * t);
            v.setY(t * h);
        }
        p.shapeVertices = mesh.vertices;
        p.shapeSize.setY(h);
    } else {
        for (int i : c.indices)
            mesh.vertices[i] += d;
        p.shapeVertices = mesh.vertices;
    }
    return p;
}
StructurePart moveShapeControls(const StructurePart &source, const std::vector<ShapeControl> &controls,
                                QVector3D delta, bool proportional) {
    if (controls.empty() || delta.isNull())
        return source;
    if (controls.size() == 1)
        return moveShapeControl(source, controls.front(), delta, proportional);
    auto part = source;
    int low = 0, high = 0;
    for (const auto &c : controls) {
        if (c.action == "min") low |= c.axes;
        if (c.action == "max") high |= c.axes;
    }
    // Opposite faces move as a pair even at the size limits.
    for (int i = 0; i < 3; ++i)
        if (low & high & (1 << i)) {
            QVector3D shift;
            shift[i] = delta[i];
            part.position += partMatrix(source).mapVector(shift);
            delta[i] = 0;
        }
    // Apply dimensions before offsets so moving the apex does not scale its offset.
    for (bool dimensions : {true, false})
        for (const auto &c : controls) {
            if (dimensions != (c.action != "vertices" && c.action != "domeTop"))
                continue;
            auto d = delta;
            for (int k = 0; k < 3; ++k)
                if (!(c.axes & (1 << k)))
                    d[k] = 0;
            if (!d.isNull())
                part = moveShapeControl(part, c, d);
        }
    return part;
}
} // namespace wb
