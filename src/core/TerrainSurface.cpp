#include "BlockLight.h"
#include "TerrainSurface.h"
#include "LiquidSurface.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
#include <unordered_set>

namespace wb {
namespace {
struct Point {
    int x, z;
};
struct Tree {
    const SurfaceGrid &g;
    std::vector<float> errors;
    bool boundary;
    int index(Point p) const { return p.z * (g.size + 1) + p.x; }
    bool leaf(Point a, Point c) const { return std::abs(a.x - c.x) + std::abs(a.z - c.z) <= 1; }
    float build(Point a, Point b, Point c) {
        if (leaf(a, c))
            return 0;
        Point m{(a.x + b.x) / 2, (a.z + b.z) / 2};
        const float local = std::abs(g.heights[index(m)] - (g.heights[index(a)] + g.heights[index(b)]) * .5f);
        auto childError = [&](Point p, Point q, Point r) {
            if (leaf(p, r))
                return 0.f;
            return errors[index({(p.x + q.x) / 2, (p.z + q.z) / 2})];
        };
        const float child = std::max(childError(c, a, m), childError(b, c, m));
        // Triangle inequality: |reference-parent| <= |reference-child| +
        // |child-parent|. The second term attains its maximum at m. Merely
        // max(local, child) is NOT a bound against the complete reference.
        float bound = local + child;
        const int width = g.clipWidth ? g.clipWidth : g.size, depth = g.clipDepth ? g.clipDepth : g.size;
        if ((std::min({a.x, b.x, c.x}) < width && std::max({a.x, b.x, c.x}) > width) ||
            (std::min({a.z, b.z, c.z}) < depth && std::max({a.z, b.z, c.z}) > depth))
            bound = std::numeric_limits<float>::infinity();
        if (boundary && (m.x == 0 || m.z == 0 || m.x == g.size || m.z == g.size))
            bound = std::numeric_limits<float>::infinity();
        if (boundary && (m.x == width || m.z == depth))
            bound = std::numeric_limits<float>::infinity();
        // Both sides of a diamond use one split decision, preventing T cracks.
        errors[index(m)] = std::max(errors[index(m)], bound);
        return bound;
    }
    void appendTriangles(Point a, Point b, Point c, float tolerance, SurfaceTopology &out) const {
        if (!leaf(a, c)) {
            Point m{(a.x + b.x) / 2, (a.z + b.z) / 2};
            if (errors[index(m)] > tolerance) {
                appendTriangles(c, a, m, tolerance, out);
                appendTriangles(b, c, m, tolerance, out);
                return;
            }
            out.certifiedError = std::max(out.certifiedError, errors[index(m)]);
        }
        out.indices.insert(out.indices.end(), {uint32_t(index(a)), uint32_t(index(b)), uint32_t(index(c))});
    }
};

// The editable ground below imported lava stays unchanged. Only the visible
// surface (including the transition to exact voxels) follows the molten top.
static int visibleHeight(const World &w, int x, int z, int h) {
    if (!w.imported && !w.moltenColumn(x,z)) return h;
    const int top = w.columnTop(x, z, h);
    return top > h && w.palette[w.blockAtHeight(x, top, z, h)].name == "minecraft:lava" ? top : h;
}

static float displayHeight(const World &w, int x, int z, int h) {
    const int top = visibleHeight(w, x, z, h);
    if (top != h && freeLiquidTop(w, w.blockAtHeight(x,top+1,z,h)))
        return liquidSurface(top);
    return float(top + 1);
}

// Subtract the READY exact rectangle from the continuous surface. Each clipped
// boundary segment is joined to the adjacent voxel's actual terrain top, rather
// than drawing a world-depth skirt or letting the heightfield cover a cave.
// Both representations are published together by Editor, so there is no frame
// with a cutout but missing chunks. Navigation only invalidates affected patches.
void cutExactArea(ChunkMesh &mesh, const World &w, const QRect &area) {
    mesh.referenceVertices = mesh.opaque.size();
    mesh.surfaceCutout = area;
    if (area.isEmpty())
        return;
    const float left = float(area.x()), right = float(area.x() + area.width());
    const float top = float(area.y()), bottom = float(area.y() + area.height());
    auto interpolate = [](const Vertex &a, const Vertex &b, float t) {
        auto mix = [t](float x, float y) { return x + (y - x) * t; };
        const auto n = QVector3D(mix(a.nx, b.nx), mix(a.ny, b.ny), mix(a.nz, b.nz)).normalized();
        return Vertex{mix(a.x, b.x), mix(a.y, b.y), mix(a.z, b.z), n.x(),
                      n.y(),         n.z(),         mix(a.r, b.r), mix(a.g, b.g),
                      mix(a.b, b.b), mix(a.a, b.a), mix(a.u, b.u), mix(a.v, b.v)};
    };
    auto distance = [&](const Vertex &v, int side) {
        switch (side) {
        case 0:
            return v.x - left;
        case 1:
            return right - v.x;
        case 2:
            return v.z - top;
        default:
            return bottom - v.z;
        }
    };
    auto clip = [&](const std::vector<Vertex> &p, int side, bool inside) {
        std::vector<Vertex> out;
        if (p.empty())
            return out;
        auto a = p.back();
        float da = distance(a, side) * (inside ? 1 : -1);
        for (const auto &b : p) {
            const float db = distance(b, side) * (inside ? 1 : -1);
            if ((da >= 0) != (db >= 0))
                out.push_back(interpolate(a, b, da / (da - db)));
            if (db >= 0)
                out.push_back(b);
            a = b;
            da = db;
        }
        return out;
    };
    auto append = [&](const std::vector<Vertex> &p) {
        if (p.size() < 3)
            return;
        double twiceArea = 0;
        for (size_t i = 0; i < p.size(); ++i) {
            const auto &a = p[i], &b = p[(i + 1) % p.size()];
            twiceArea += double(a.x - p[0].x) * (b.z - p[0].z) - double(b.x - p[0].x) * (a.z - p[0].z);
        }
        if (std::abs(twiceArea) < .000001)
            return;
        const auto first = uint32_t(mesh.opaque.size());
        mesh.opaque.insert(mesh.opaque.end(), p.begin(), p.end());
        for (uint32_t i = 1; i + 1 < p.size(); ++i)
            mesh.opaqueIndices.insert(mesh.opaqueIndices.end(), {first, first + i, first + i + 1});
        for (size_t i = 0; i < p.size(); ++i) {
            auto a = p[i], b = p[(i + 1) % p.size()];
            for (int side = 0; side < 4; ++side) {
                if (std::abs(distance(a, side)) > .0001f || std::abs(distance(b, side)) > .0001f)
                    continue;
                float start = side < 2 ? a.z : a.x, end = side < 2 ? b.z : b.x;
                if (start > end) {
                    std::swap(start, end);
                    std::swap(a, b);
                }
                if (end - start < .0001f)
                    continue;
                float cursor = std::max(start, side < 2 ? top : left),
                      stop = std::min(end, side < 2 ? bottom : right);
                while (cursor < stop - .0001f) {
                    const int column = int(std::floor(cursor + .00001f));
                    const float next = std::min(stop, float(column + 1));
                    const int x = side < 2 ? (side == 0 ? area.left() : area.right()) : column;
                    const int z = side >= 2 ? (side == 2 ? area.top() : area.bottom()) : column;
                    // Only join two populated surfaces here. Exterior walls
                    // follow the surviving rim after every cut has completed.
                    if (!w.visiblePartition(x,z) ||
                        !w.visiblePartition(x + (side == 1) - (side == 0),
                                            z + (side == 3) - (side == 2))) {
                        cursor = next;
                        continue;
                    }
                    const float height = displayHeight(w, x, z, w.height(x, z));
                    auto p0 = interpolate(a, b, (cursor - start) / (end - start));
                    auto p1 = interpolate(a, b, (next - start) / (end - start));
                    auto p2 = p1, p3 = p0;
                    p2.y = p3.y = height;
                    for (auto *v : {&p0, &p1, &p2, &p3}) {
                        v->nx = side == 0 ? -1.f : side == 1 ? 1.f : 0.f;
                        v->ny = 0;
                        v->nz = side == 2 ? -1.f : side == 3 ? 1.f : 0.f;
                    }
                    const auto k = uint32_t(mesh.opaque.size());
                    mesh.opaque.insert(mesh.opaque.end(), {p0, p1, p2, p3});
                    mesh.opaqueIndices.insert(mesh.opaqueIndices.end(), {k, k + 1, k + 2, k, k + 2, k + 3});
                    cursor = next;
                }
            }
        }
    };
    auto indices = std::move(mesh.opaqueIndices);
    mesh.opaqueIndices.clear();
    for (size_t i = 0; i < indices.size(); i += 3) {
        const auto a = mesh.opaque[indices[i]], b = mesh.opaque[indices[i + 1]],
                   c = mesh.opaque[indices[i + 2]];
        // Seams emitted by an earlier cut have zero projected area. They
        // already terminate at the boundary and must survive adjacent cuts.
        if ((a.ny == 0 && b.ny == 0 && c.ny == 0) ||
            std::max({a.x, b.x, c.x}) < left || std::min({a.x, b.x, c.x}) > right ||
            std::max({a.z, b.z, c.z}) < top || std::min({a.z, b.z, c.z}) > bottom) {
            mesh.opaqueIndices.insert(mesh.opaqueIndices.end(), {indices[i], indices[i + 1], indices[i + 2]});
            continue;
        }
        std::vector<Vertex> remaining{a, b, c};
        for (int side = 0; side < 4 && !remaining.empty(); ++side) {
            append(clip(remaining, side, false));
            remaining = clip(remaining, side, true);
        }
    }
}

// Derive walls from the final top triangles. Both preview fans and RTIN
// patches use half-column borders, and clipping can introduce fractional
// endpoints. Using those very endpoints keeps the walls attached to the rim
// and lets exact chunks and cave meshes own their cutouts.
void appendExposedSides(ChunkMesh &mesh, const World &w, const SurfaceMaterials &materials,
                        const QRect &r, bool mixed) {
    const int west=w.originX, north=w.originZ, east=west+w.width, south=north+w.depth;
    if (!mixed && r.x()!=west && r.y()!=north &&
        r.x()+r.width()!=east-1 && r.y()+r.height()!=south-1) return;
    struct Span {
        bool alongZ;
        int plane, outward;
        float start, end, y0, y1;
    };
    std::vector<Span> spans;
    auto edge = [&](const Vertex &a, const Vertex &b, const Vertex &opposite) {
        const bool alongZ=a.x==b.x;
        if (!alongZ && a.z!=b.z) return;
        const float plane=alongZ ? a.x : a.z;
        const int k=int(plane);
        const bool outer=alongZ ? k==west || k==east : k==north || k==south;
        if (k!=plane || (!outer && (!mixed || k%16))) return;
        const float interior=alongZ ? opposite.x : opposite.z;
        if (interior==plane) return;
        const int direction=interior<plane ? 1 : -1;
        const bool swap=alongZ ? a.z>b.z : a.x>b.x;
        const auto &p=swap?b:a, &q=swap?a:b;
        const float lo=alongZ ? p.z : p.x, hi=alongZ ? q.z : q.x;
        if (hi<=lo) return;
        auto y=[&](float u) {
            if (u==lo) return p.y;
            if (u==hi) return q.y;
            return p.y+(q.y-p.y)*((u-lo)/(hi-lo));
        };
        for (float t=lo;t<hi;) {
            const int cell=int(std::floor(t));
            const float next=mixed ? std::min(hi,float((floorDiv(cell,16)+1)*16)) : hi;
            const int inner=k-(direction>0), outerCell=inner+direction;
            if ((!mixed || (alongZ ? w.visiblePartition(inner,cell) && !w.visiblePartition(outerCell,cell)
                                   : w.visiblePartition(cell,inner) && !w.visiblePartition(cell,outerCell))))
                spans.push_back({alongZ,k,direction,t,next,y(t),y(next)});
            t=next;
        }
    };
    for (size_t i=0;i<mesh.opaqueIndices.size();i+=3) {
        const auto &a=mesh.opaque[mesh.opaqueIndices[i]], &b=mesh.opaque[mesh.opaqueIndices[i+1]],
                   &c=mesh.opaque[mesh.opaqueIndices[i+2]];
        if (!a.ny && !b.ny && !c.ny) continue;
        edge(a,b,c);
        edge(b,c,a);
        edge(c,a,b);
    }
    if (spans.empty()) return;
    std::sort(spans.begin(),spans.end(),[](const Span &a,const Span &b) {
        return std::tie(a.alongZ,a.plane,a.outward,a.start)<std::tie(b.alongZ,b.plane,b.outward,b.start);
    });
    constexpr float base=World::MinY;
    const auto stone=materials.colors.at(Stone);
    for (size_t i=0;i<spans.size();) {
        Span s=spans[i++];
        // Most flat maps only need two quads per exposed patch edge.
        while (i<spans.size() && s.y0==s.y1) {
            const auto &n=spans[i];
            if (n.alongZ!=s.alongZ || n.plane!=s.plane || n.outward!=s.outward ||
                n.start!=s.end || n.y0!=s.y1 || n.y1!=s.y1) break;
            s.end=n.end;
            ++i;
        }
        if (std::max(s.y0,s.y1)<=base) continue;
        const float nx=s.alongZ?float(s.outward):0.f, nz=s.alongZ?0.f:float(s.outward);
        auto band=[&](float top0,float top1,float bottom0,float bottom1,const QVector4D &color) {
            if (top0<=bottom0 && top1<=bottom1) return;
            auto v=[&](float t,float y) {
                return Vertex{s.alongZ?float(s.plane):t,y,s.alongZ?t:float(s.plane),
                              nx,0,nz,color.x(),color.y(),color.z(),1,-1,-1};
            };
            const auto k=uint32_t(mesh.opaque.size());
            mesh.opaque.insert(mesh.opaque.end(),{v(s.start,top0),v(s.end,top1),v(s.end,bottom1),v(s.start,bottom0)});
            const bool reverse=s.alongZ ? nx<0 : nz>0;
            if (top1>bottom1) mesh.opaqueIndices.insert(mesh.opaqueIndices.end(),{k,k+(reverse?2u:1u),k+(reverse?1u:2u)});
            if (top0>bottom0) mesh.opaqueIndices.insert(mesh.opaqueIndices.end(),{k,k+(reverse?3u:2u),k+(reverse?2u:3u)});
        };
        const float y0=std::max(base,s.y0-4.f), y1=std::max(base,s.y1-4.f);
        const auto soil=materials.colors.at((s.y0+s.y1)*.5f<=w.seaLevel+2 ? Sand : Dirt);
        band(s.y0,s.y1,y0,y1,soil);
        band(y0,y1,base,base,stone);
    }
    mesh.lower.setY(base);
}

// Sparse patch planning is proportional to 16x16 ownership cells. Keep the
// regular tile numbering (the renderer and undo queues use it as an index).
// Solid clipping includes the extra row and column shared with the next patch.
// Each patch owns whole water columns, including the half-block at its edges.
struct PartitionCuts {
    std::vector<QRect> hidden;
    bool empty = false;
    PartitionCuts(const World &w,const QRect &area) {
        if (!w.heights.partitions || !w.heights.partitions->sparse) return;
        empty = true;
        const auto samples = area.adjusted(0,0,1,1);
        auto collect = [&](const QRect &r, std::vector<QRect> &out) {
            std::map<std::pair<int,int>,size_t> last;
            const int x0 = floorDiv(r.left(),16)*16, z0 = floorDiv(r.top(),16)*16;
            for (int z=z0; z<=r.bottom(); z+=16) {
                auto include = [&](int x) {
                    if (!w.visiblePartition(x,z)) return true;
                    empty = false;
                    return false;
                };
                for (int x=x0; x<=r.right();) {
                    if (!include(x)) { x+=16; continue; }
                    int start=x;
                    do { x+=16; } while (x<=r.right() && include(x));
                    // Keep the clipping edges on actual partition boundaries.
                    const auto rect = QRect(start,z,x-start,16);
                    const auto key = std::make_pair(start,x);
                    auto existing = last.find(key);
                    if (existing != last.end() && out[existing->second].bottom()+1==rect.top())
                        out[existing->second].setBottom(rect.bottom());
                    else {
                        last[key]=out.size();
                        out.push_back(rect);
                    }
                }
            }
        };
        collect(samples,hidden);
    }
    void clip(ChunkMesh &mesh,const World &w) const {
        if (hidden.empty() || empty) return;
        const auto cut=mesh.surfaceCutout;
        const auto vertices=mesh.referenceVertices;
        for (const auto &r:hidden) cutExactArea(mesh,w,r);
        mesh.surfaceCutout=cut;
        mesh.referenceVertices=vertices;
        if (mesh.opaqueIndices.empty()) {
            mesh.opaque.clear();
            mesh.referenceVertices=0;
        }
    }
    // Exterior generator settings control Minecraft export. They do not add
    // any editable or reflective water to a hole in the viewport.
    void setEmpty(ChunkMesh &mesh,const QRect &area) const {
        const float y=float(World::MinY);
        mesh.lower = {float(area.x()),y,float(area.y())};
        mesh.upper = {float(area.right()+2),y,float(area.bottom()+2)};
        mesh.center = (mesh.lower+mesh.upper)*.5f;
    }
};

// Match authoritative sea-level cells exactly, including explicit air/solid
// overrides. Merge identical row runs instead of emitting two triangles per
// submerged column. The exact region owns its own water faces at every height.
bool appendSeaSurface(ChunkMesh &mesh, const World &w, const FarTile &tile, const SurfaceGrid &grid,
                      const QVector4D &color, const QRect &exactArea, const std::atomic_bool *cancelled,
                      const std::vector<QRect> &editCutouts = {}) {
    const auto r = tile.area;
    const int width = r.width() + (r.x() + r.width() == w.originX + w.width - 1);
    const int depth = r.height() + (r.y() + r.height() == w.originZ + w.depth - 1);
    const int side = grid.size + 1;
    // Emit runs of equal-level, equal-depth water. Exposed steps need just
    // one vertical quad per column, including the whole face of a waterfall.
    if (w.generated && w.generated->channels) {
        const auto &channels = *w.generated->channels;
        const auto area = channels.bounds.intersected(QRect(r.x(),r.y(),width,depth));
        auto visibleTop = [&](int x,int z) -> int {
            if (!channels.bounds.contains(x,z) || !w.visiblePartition(x,z)) return World::MinY;
            const auto it = channels.top.find(w.column(x,z));
            if (it == channels.top.end() || it->second == w.seaLevel ||
                (it->second < w.seaLevel && !w.seaExcluded(x,z))) return World::MinY;
            const int level = it->second;
            const auto above = w.block(x,level+1,z);
            return isWaterBlock(w, w.block(x,level,z)) && freeLiquidTop(w, above)
                ? level : World::MinY;
        };
        auto quad = [&](QVector3D a,QVector3D b,QVector3D c,QVector3D d,QVector3D n,float waterDepth,int wx,int wz) {
            const auto tint=w.waterVertex(color,wx,wz);
            for (auto p : {a,b,c,a,c,d})
                mesh.water.push_back({p.x(),p.y(),p.z(),n.x(),n.y(),n.z(),tint.x(),tint.y(),tint.z(),
                                      std::clamp(waterDepth/64.f,0.f,1.f),-1,-1});
        };
        // Two distant lakes should not make us scan the dry land between them.
        const int stride = (w.width + 63) / 64;
        for (int pz=(area.top()-w.originZ)/64; !area.isEmpty() && pz<=(area.bottom()-w.originZ)/64; ++pz)
            for (int px=(area.left()-w.originX)/64; px<=(area.right()-w.originX)/64; ++px) {
                const auto page=channels.wetPages.find(pz*stride+px);
                if (page==channels.wetPages.end()) continue;
                const auto wet=area.intersected(page->second);
                if (wet.isEmpty()) continue;
                for (int z=wet.top(); z<=wet.bottom(); ++z) {
                    if (cancelled && cancelled->load()) return false;
                    int start=0, roof=World::MinY, runDepth=0;
                    for (int x=wet.left(); x<=wet.right()+1; ++x) {
                        const bool skip=x>wet.right() || exactArea.contains(x,z) ||
                            std::any_of(editCutouts.begin(),editCutouts.end(),[&](const QRect &a){return a.contains(x,z);});
                        const int top=skip?World::MinY:visibleTop(x,z);
                        const int bed=top==World::MinY?top:w.height(x,z);
                        if (top!=roof || top-bed!=runDepth ||
                            (w.biomeMarkers && roof!=World::MinY && w.markedBiomeAt(start,z)!=w.markedBiomeAt(x,z))) {
                            if (roof!=World::MinY) {
                                const float a=float(start),b=float(x),y=liquidSurface(roof),s=float(z);
                                quad({a,y,s},{a,y,s+1},{b,y,s+1},{b,y,s},{0,1,0},float(runDepth),start,z);
                            }
                            start=x;roof=top;runDepth=top-bed;
                        }
                        if (top==World::MinY) continue;
                        for (QPoint delta : {QPoint(1,0),QPoint(-1,0),QPoint(0,1),QPoint(0,-1)}) {
                            const int i=x+delta.x(), j=z+delta.y();
                            if (!w.contains(i,0,j)) continue;
                            const int sea=w.seaExcluded(i,j) ? World::MinY : w.seaLevel;
                            const float low=std::max(float(std::max(bed, w.height(i,j)) + 1),
                                                     liquidSurface(std::max(sea, visibleTop(i,j))));
                            const float high=liquidSurface(top);
                            if (low>=high) continue;
                            const QVector3D n(float(delta.x()),0,float(delta.y()));
                            const QVector3D mid=QVector3D(x+.5f,high,z+.5f)+.5f*n;
                            const QVector3D t(-n.z()*.5f,0,n.x()*.5f),drop(0,high-low,0);
                            quad(mid-t,mid+t,mid+t-drop,mid-t-drop,n,high-low,x,z);
                        }
                    }
                }
            }
    }
    // Cache the original depth sampling coordinates, including the final
    // world-edge column and the padded samples of a rectangular tile.
    auto samples = [&](int count, int extent) {
        std::vector<int> indices(count + 1);
        for (int i = 0; i <= count; ++i)
            indices[i] = extent > 0 ? int(std::lround(double(std::min(i, extent)) * grid.size / extent)) : 0;
        return indices;
    };
    const auto xs = samples(width, r.width()), zs = samples(depth, r.height());
    auto depthAt = [&](int x, int z) {
        const float terrain = grid.heights[size_t(zs[z]) * side + xs[x]] - 1.f;
        return std::clamp((float(w.seaLevel) - terrain) / 64.f, 0.f, 1.f);
    };
    auto append = [&](const QRect &rect) {
        const float y = liquidSurface(w.seaLevel);
        const float x0 = float(r.x() + rect.left()), x1 = float(r.x() + rect.right() + 1);
        const float z0 = float(r.y() + rect.top()), z1 = float(r.y() + rect.bottom() + 1);
        const auto tint=w.waterVertex(color,int(x0),int(z0));
        auto v = [&](float x, float z, float depth) {
            return Vertex{x, y, z, 0, 1, 0, tint.x(), tint.y(), tint.z(), depth, -1, -1};
        };
        const float d00 = depthAt(rect.left(), rect.top());
        const float d10 = depthAt(rect.right() + 1, rect.top());
        const float d01 = depthAt(rect.left(), rect.bottom() + 1);
        const float d11 = depthAt(rect.right() + 1, rect.bottom() + 1);
        mesh.water.insert(mesh.water.end(), {v(x0, z0, d00), v(x1, z1, d11), v(x1, z0, d10), v(x0, z0, d00),
                                             v(x0, z1, d01), v(x1, z1, d11)});
    };
    // Retain the 2x2 near-shore sampling and diagonal wherever the shader
    // interpolates a depth gradient. Only constant-depth, coplanar quads
    // can lose their shared edge without changing any interpolated value.
    // Join across the row first, then down adjacent rows of the same span.
    auto sameBiome=[&](int ax,int az,int bx,int bz) {
        return !w.biomeMarkers || w.markedBiomeAt(r.x()+ax,r.y()+az)==w.markedBiomeAt(r.x()+bx,r.y()+bz);
    };
    struct Strip { QRect rect; float depth = 0; };
    Strip row;
    std::vector<Strip> columns(width);
    auto flushRow = [&] {
        if (row.rect.isEmpty()) return;
        auto &column = columns[row.rect.left()];
        if (!column.rect.isEmpty() && column.rect.bottom() + 1 == row.rect.top() &&
            column.rect.right() == row.rect.right() && column.depth == row.depth &&
            sameBiome(column.rect.x(),column.rect.y(),row.rect.x(),row.rect.y())) {
            column.rect.setBottom(row.rect.bottom());
        } else {
            if (!column.rect.isEmpty()) append(column.rect);
            column = row;
        }
        row = {};
    };
    auto finish = [&](const QRect &rect) {
        const float d = depthAt(rect.left(), rect.top());
        if (d != depthAt(rect.right() + 1, rect.top()) || d != depthAt(rect.left(), rect.bottom() + 1) ||
            d != depthAt(rect.right() + 1, rect.bottom() + 1)) {
            flushRow();
            append(rect);
        } else if (!row.rect.isEmpty() && row.rect.right() + 1 == rect.left() && row.depth == d &&
                   row.rect.top() == rect.top() && row.rect.bottom() == rect.bottom() &&
                   sameBiome(row.rect.x(),row.rect.y(),rect.x(),rect.y())) {
            row.rect.setRight(rect.right());
        } else {
            flushRow();
            row = {rect, d};
        }
    };
    // Row runs are already in ascending X order. A linear merge avoids a
    // tree allocation per shallow quad on very large flat oceans.
    std::vector<QRect> previous, current;
    for (int z = 0; z < depth; ++z) {
        if (cancelled && cancelled->load())
            return false;
        current.clear();
        size_t next = 0;
        auto wet = [&](int x) {
            const int wx = r.x() + x, wz = r.y() + z;
            if (!w.visiblePartition(wx,wz) || exactArea.contains(wx, wz) || std::any_of(editCutouts.begin(), editCutouts.end(),
                                                         [&](const auto &r) { return r.contains(wx, wz); }))
                return false;
            const int h = int(grid.heights[size_t(z) * side + x]) - 1;
            const auto above = w.blockAtHeight(wx, w.seaLevel + 1, wz, h);
            return isWaterBlock(w, w.blockAtHeight(wx, w.seaLevel, wz, h)) && freeLiquidTop(w, above);
        };
        for (int x = 0; x < width;) {
            if (!wet(x)) {
                ++x;
                continue;
            }
            const int start = x++;
            const bool deep = depthAt(start, z) >= 10.f / 64.f;
            while (x < width && (deep ? depthAt(x, z) >= 10.f / 64.f : x - start < 2) && wet(x) && sameBiome(start,z,x,z))
                ++x;
            while (next < previous.size() && previous[next].left() < start)
                finish(previous[next++]);
            if (next < previous.size() && previous[next].left() == start &&
                previous[next].right() + 1 == x && (deep || previous[next].height() < 2) &&
                sameBiome(start,z,start,previous[next].top())) {
                current.push_back(previous[next++]);
                current.back().setBottom(z);
            } else {
                current.emplace_back(start, z, x - start, 1);
            }
        }
        while (next < previous.size()) finish(previous[next++]);
        flushRow();
        previous.swap(current);
    }
    for (const auto &rect : previous) finish(rect);
    flushRow();
    for (const auto &column : columns)
        if (!column.rect.isEmpty()) append(column.rect);
    return true;
}
} // namespace
SurfaceTopology triangulateSurface(const SurfaceGrid &grid, float tolerance, bool fullBoundary) {
    if (grid.size < 1 || grid.size > 1024 || (grid.size & (grid.size - 1)) ||
        grid.heights.size() != size_t(grid.size + 1) * (grid.size + 1) || !std::isfinite(tolerance) ||
        tolerance < 0 || grid.clipWidth < 0 || grid.clipWidth > grid.size || grid.clipDepth < 0 ||
        grid.clipDepth > grid.size)
        throw std::invalid_argument("Invalid surface grid or tolerance");
    for (float h : grid.heights)
        if (!std::isfinite(h))
            throw std::invalid_argument("Non-finite terrain height");
    Tree tree{grid, std::vector<float>(grid.heights.size(), 0), fullBoundary};
    const Point nw{0, 0}, se{grid.size, grid.size}, ne{grid.size, 0}, sw{0, grid.size};
    // Breadth-first generation followed by bottom-up processing closes diamonds
    // on BOTH sides before any parent reads their error. A recursive root-by-root
    // pass can miss splits introduced later by the other root.
    std::vector<std::array<Point, 3>> nodes{{nw, se, ne}, {se, nw, sw}};
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto [a, b, c] = nodes[i];
        const Point m{(a.x + b.x) / 2, (a.z + b.z) / 2};
        if (!tree.leaf(c, m)) {
            nodes.push_back({c, a, m});
            nodes.push_back({b, c, m});
        }
    }
    for (auto it = nodes.rbegin(); it != nodes.rend(); ++it)
        tree.build((*it)[0], (*it)[1], (*it)[2]);
    SurfaceTopology result;
    tree.appendTriangles(nw, se, ne, tolerance, result);
    tree.appendTriangles(se, nw, sw, tolerance, result);
    return result;
}
MeshPtr buildSeaPreview(const MeshScene &scene, float surface) {
    auto mesh = std::make_shared<ChunkMesh>();
    const auto &index = scene.partitions;
    const bool sparse = index && index->sparse;
    mesh->water.reserve(sparse ? index->regions.size()*6 : 6);
    QRect occupied;
    auto append = [&](const QRect &r) {
        if (r.isEmpty()) return;
        occupied |= r;
        auto vertex = [&](int x, int z) {
            return Vertex{float(x),surface,float(z),0,1,0,.2f,.4f,.8f,1,0,0};
        };
        const auto a=vertex(r.left(),r.top()), b=vertex(r.left(),r.bottom()+1);
        const auto c=vertex(r.right()+1,r.bottom()+1), d=vertex(r.right()+1,r.top());
        mesh->water.insert(mesh->water.end(),{a,b,c,a,c,d});
    };
    if (sparse) {
        for (const auto &region:index->regions)
            if (!region.unloaded) append(region.area.intersected(scene.worldArea));
    } else append(scene.worldArea);
    // An empty mesh still replaces the previously committed sea when the
    // last partition is unloaded. Both Qt and Wicked use this same stream.
    mesh->lower={float(occupied.left()),surface,float(occupied.top())};
    mesh->upper={float(occupied.right()+1),surface,float(occupied.bottom()+1)};
    mesh->center=(mesh->lower+mesh->upper)*.5f;
    return mesh;
}

std::vector<FarTile> planSurfaceTiles(const World &w, int patchSize) {
    if (patchSize < 16 || patchSize > 1024 || (patchSize & (patchSize - 1)))
        throw std::invalid_argument("Invalid terrain patch size");
    std::vector<FarTile> result;
    for (int z = 0; z < w.depth - 1; z += patchSize)
        for (int x = 0; x < w.width - 1; x += patchSize) {
            int width = std::min(patchSize, w.width - 1 - x), depth = std::min(patchSize, w.depth - 1 - z);
            int n = 1;
            while (n < std::max(width, depth))
                n *= 2;
            result.push_back({QRect(w.originX + x, w.originZ + z, width, depth), n, {}});
        }
    return result;
}
// Keep ground elevation for sculpting and water. The overview should still show
// tree crowns, snow layers and roofs above it, just like the near voxel mesh.
static Block overviewMaterial(const World &w,int x,int z,int h) {
    if ((w.imported || w.moltenColumn(x,z)) && w.contains(x,0,z)) {
        const int top=w.columnTop(x,z,h);
        if (top>h) {
            const auto b=w.blockAtHeight(x,top,z,h);
            if (b!=Air && b!=Water && w.palette[b].name!="minecraft:water" &&
                w.palette[b].name!="minecraft:grass" && w.palette[b].name!="minecraft:fern")
                return b;
        }
    }
    return w.blockAtHeight(x,h,z,h);
}

// The page never blends into the background. Preserve the unused alpha
// range for emission and dry exposed lava, including recolored tiles.
static float surfaceAlpha(const World &w, Block block, int x, int z, int h) {
    const auto light = w.models[block]->emission;
    if (light == 1 && w.palette[block].name == "minecraft:lava" && (w.imported || w.moltenColumn(x,z)) &&
        w.isAir(w.blockAtHeight(x, w.columnTop(x, z, h) + 1, z, h))) return 0;
    return 1.f - .8f * light;
}

// Resolve placed lamps against the same voxels as a near chunk. A light
// can be several metres above the sampled terrain and in an adjacent tile.
// Only receivers overlapping a source halo need rays. Gesture meshes reuse
// their sparse vertices instead of building a full-resolution color page.
static bool lightPlacedSurface(const World &w, const QRect &r, QImage *page, ChunkMesh *preview,
                               const std::atomic_bool *cancelled) {
    if ((w.overrides.empty() && w.layerCells.empty() && (!w.generated || w.generated->cells.empty())) ||
        std::none_of(w.models.begin(), w.models.end(),
                     [](const auto &model) { return model && model->emission > 0; }))
        return false;
    constexpr int reach = World::LavaReach;
    const QRect area = r.adjusted(-1, -1, 2, 2);
    const QRect halo = area.adjusted(-reach, -reach, reach, reach)
                           .intersected(QRect(w.originX, w.originZ, w.width, w.depth));
    VoxelLights lights;
    std::vector<int> heights;
    auto height = [&](int x, int z) {
        if (heights.empty())
            heights.resize(halo.width() * halo.height(), World::MinY - 2);
        int &h = heights[(z - halo.top()) * halo.width() + x - halo.left()];
        if (h == World::MinY - 2) h = w.height(x, z);
        return h;
    };
    // The overwhelmingly common one-layer case needs no duplicate tracking.
    const bool overlapping = int(!w.overrides.empty()) + int(!w.layerCells.empty()) +
                             int(w.generated && !w.generated->cells.empty()) > 1;
    std::unordered_set<uint64_t> seen;
    auto gather = [&](const auto &store) {
        if (store.empty()) return;
        for (int cz = (halo.top() - w.originZ) / 16; cz <= (halo.bottom() - w.originZ) / 16; ++cz) {
            if (cancelled && cancelled->load()) return;
            for (int cx = (halo.left() - w.originX) / 16; cx <= (halo.right() - w.originX) / 16; ++cx) {
                const auto *cells = store.page(cz * w.chunksX() + cx);
                if (!cells) continue;
                for (const auto &[key, block] : *cells) {
                    if (w.models[block]->emission <= 0) continue;
                    int x, y, z;
                    w.decode(key, x, y, z);
                    if (!halo.contains(x, z)) continue;
                    // Continuous lava already has a dedicated heightfield pass.
                    if (w.palette[block].name == "minecraft:lava" && w.moltenColumn(x, z)) continue;
                    if (w.blockAtHeight(x, y, z, height(x, z)) != block ||
                        (overlapping && !seen.insert(key).second))
                        continue;
                    lights.add(w, x, y, z, block);
                }
            }
        }
    };
    gather(w.overrides);
    gather(w.layerCells);
    if (w.generated) gather(w.generated->cells);
    if (lights.buckets.empty() || (cancelled && cancelled->load())) return false;

    VoxelLights::Receivers faces;
    auto receive = [&](int index, int x, int y, int z) {
        faces[VoxelLights::key(x, y, z)].push_back({index, {x, y, z}, 1, 1});
    };
    if (preview) {
        for (int i = 0; i < int(preview->opaque.size()); ++i) {
            const auto &v = preview->opaque[i];
            if (v.a != 1.f) continue;
            const int x = std::clamp(int(std::floor(v.x)), halo.left(), halo.right());
            const int z = std::clamp(int(std::floor(v.z)), halo.top(), halo.bottom());
            const int y = int(v.y);
            if (y <= w.seaLevel && w.blockAtHeight(x, y, z, height(x, z)) == Water) continue;
            receive(i, x, y, z);
        }
    } else {
        // A sparse lamp needs at most 37x37 samples. Merge overlapping
        // rectangles only within each tile so distant lamps stay independent.
        std::map<std::pair<int, int>, QRect> covered;
        constexpr int side = VoxelLights::tile;
        for (const auto &[key, sources] : lights.buckets)
            for (const auto &s : sources) {
                const int d = s.lamp.level;
                const auto box = area.intersected(QRect(s.x - d, s.z - d, 2 * d + 1, 2 * d + 1));
                if (box.isEmpty()) continue;
                for (int x = floorDiv(box.left(), side); x <= floorDiv(box.right(), side); ++x)
                    for (int z = floorDiv(box.top(), side); z <= floorDiv(box.bottom(), side); ++z)
                        covered[{x, z}] |= box.intersected(QRect(x * side, z * side, side, side));
            }
        for (const auto &[key, region] : covered) {
            if (cancelled && cancelled->load()) return false;
            for (int iz = region.top(); iz <= region.bottom(); ++iz)
                for (int ix = region.left(); ix <= region.right(); ++ix) {
                    const int px = ix - area.left(), pz = iz - area.top();
                    if (page->constScanLine(pz)[4 * px + 3] != 255) continue;
                    const int x = std::clamp(ix, halo.left(), halo.right());
                    const int z = std::clamp(iz, halo.top(), halo.bottom());
                    const int h = height(x, z), y = visibleHeight(w, x, z, h) + 1;
                    if (w.blockAtHeight(x, y, z, h) == Water || w.blockAtHeight(x, y - 1, z, h) == Water)
                        continue;
                    receive(pz * area.width() + px, x, y, z);
                }
        }
    }
    lights.illuminate(w, faces, [&](int x, int y, int z) -> Block {
        if (!halo.contains(x, z) || !w.contains(x, y, z)) return Air;
        return w.blockAtHeight(x, y, z, height(x, z));
    }, preview ? VoxelLights::Pass::Preview : VoxelLights::Pass::Full, cancelled);
    bool changed = false;
    for (const auto &[key, group] : faces) {
        for (const auto &face : group) {
            if (face.material <= Vertex::Incident) continue;
            changed = true;
            if (preview) {
                preview->opaque[face.index].a = face.material;
                continue;
            }
            const int x = face.index % area.width(), z = face.index / area.width();
            const auto c = page->pixelColor(x, z);
            const auto energy = Vertex::incident(face.material);
            const float peak = std::max({energy.x(), energy.y(), energy.z()});
            // Preserve source hue and pack the additional light into the existing
            // mipmapped RGBA page. Stay above alpha .2 reserved for dry lava.
            const auto tint = (QVector3D(1, 1, 1) + energy) / (1.f + peak);
            auto lit = [&](float color, float hue) {
                return std::min(1.f, color * hue * (1.f + .13f * peak));
            };
            page->setPixelColor(x, z, QColor::fromRgbF(lit(c.redF(), tint.x()), lit(c.greenF(), tint.y()),
                                                       lit(c.blueF(), tint.z()), 1.f - .45f * peak));
        }
    }
    return changed;
}

std::vector<Qt::Edges> matchedPreviewEdges(std::span<const int> strides, int columns) {
    if (columns <= 0 || strides.size() % columns)
        throw std::invalid_argument("Invalid preview grid");
    std::vector<Qt::Edges> edges(strides.size());
    for (int i = 0; i < int(strides.size()); ++i) {
        if (!strides[i]) continue;
        if (i % columns && strides[i] == strides[i - 1]) {
            edges[i] |= Qt::LeftEdge;
            edges[i - 1] |= Qt::RightEdge;
        }
        if (i >= columns && strides[i] == strides[i - columns]) {
            edges[i] |= Qt::TopEdge;
            edges[i - columns] |= Qt::BottomEdge;
        }
    }
    return edges;
}

MeshPtr buildInteractiveSurfaceMesh(const World &w, const FarTile &tile, const SurfaceMaterials &in,
                                    uint64_t revision, const std::atomic_bool *cancelled, int stride,
                                    Qt::Edges sparseEdges) {
    if (stride < 2 || stride > 32)
        throw std::invalid_argument("Invalid interactive stride");
    const auto r = tile.area;
    auto mesh = std::make_shared<ChunkMesh>();
    mesh->revision = revision;
    mesh->provisional = true;
    mesh->previewStride = uint8_t(stride);
    mesh->sparseEdges = sparseEdges;
    const PartitionCuts cuts(w,r);
    if (cancelled && cancelled->load()) return {};
    if (cuts.empty) {
        cuts.setEmpty(*mesh,r);
        return mesh;
    }
    const bool sparse = w.heights.partitions && w.heights.partitions->sparse;
    if (!cuts.hidden.empty()) {
        // Keep coarse water quads aligned with the ownership grid.
        stride=std::min(16,stride);
        while (16%stride) --stride;
    }
    auto heights = w.heights;
    std::erase_if(heights.instances, [&](const TerrainInstance &i) {
        return !i.enabled || !i.bounds().intersects(QRectF(r.adjusted(-2, -2, 3, 3)));
    });
    const int side = r.width() + 1;
    std::vector<int32_t> ids(size_t(side) * (r.height() + 1), -1);
    const int cellsX = (r.width() + stride - 1) / stride;
    const int cellsZ = (r.height() + stride - 1) / stride;
    const bool denseLeft = !sparseEdges.testFlag(Qt::LeftEdge), denseRight = !sparseEdges.testFlag(Qt::RightEdge);
    const bool denseTop = !sparseEdges.testFlag(Qt::TopEdge), denseBottom = !sparseEdges.testFlag(Qt::BottomEdge);
    const int extra = (denseLeft + denseRight) * (r.height() - cellsZ) +
                      (denseTop + denseBottom) * (r.width() - cellsX);
    mesh->opaque.reserve((cellsX + 1) * (cellsZ + 1) + cellsX * cellsZ + extra);
    mesh->opaqueIndices.reserve(3 * (4 * cellsX * cellsZ + extra));
    const bool left = r.x() == w.originX, right = r.x() + r.width() == w.originX + w.width - 1;
    const bool top = r.y() == w.originZ, bottom = r.y() + r.height() == w.originZ + w.depth - 1;
    auto vertex = [&](int x, int z) {
        auto &id = ids[size_t(z) * side + x];
        if (id >= 0)
            return uint32_t(id);
        const int wx = r.x() + x, wz = r.y() + z;
        // The provisional mesh must sample the same road pads and channels as
        // the final color page. Keep the filtered instance list off those pads.
        const int column = w.column(wx, wz);
        const auto *generated = w.generated.get();
        const int h = [&] {
            if (generated && !generated->heights.empty()) {
                const auto it = generated->heights.find(column);
                if (it != generated->heights.end()) return it->second;
            }
            return int(heights[column]);
        }();
        const auto block = overviewMaterial(w,wx,wz,h);
        auto color = in.colors.at(block);
        color=w.tintSurface(color,block,wx,wz);
        const float px = wx + .5f + (x == 0 && left ? -.5f : x == r.width() && right ? .5f : 0.f);
        const float pz = wz + .5f + (z == 0 && top ? -.5f : z == r.height() && bottom ? .5f : 0.f);
        id = int32_t(mesh->opaque.size());
        const float top = displayHeight(w, wx, wz, h);
        const float tag = surfaceAlpha(w, block, wx, wz, h) == 0 ? Vertex::ExposedLava : 1 + w.models[block]->emission;
        mesh->opaque.push_back({px, top, pz, 0, 0, 0, color.x(), color.y(), color.z(), tag, -1, -1});
        ++mesh->sampleCount;
        return uint32_t(id);
    };
    auto triangle = [&](uint32_t a, uint32_t b, uint32_t c) {
        mesh->opaqueIndices.insert(mesh->opaqueIndices.end(), {a, b, c});
        const auto &va = mesh->opaque[a], &vb = mesh->opaque[b], &vc = mesh->opaque[c];
        auto n = QVector3D::crossProduct({vb.x - va.x, vb.y - va.y, vb.z - va.z},
                                         {vc.x - va.x, vc.y - va.y, vc.z - va.z});
        if (n.y() < 0)
            n = -n;
        for (auto k : {a, b, c}) {
            auto &v = mesh->opaque[k];
            v.nx += n.x();
            v.ny += n.y();
            v.nz += n.z();
        }
    };
    // Each coarse cell is a centre fan. Only cells touching the patch border
    // add per-column edge vertices, matching the full-resolution neighbour.
    for (int z = 0; z < r.height(); z += stride) {
        if (cancelled && cancelled->load())
            return {};
        const int z1 = std::min(z + stride, r.height());
        for (int x = 0; x < r.width(); x += stride) {
            const int x1 = std::min(x + stride, r.width());
            // At most four edges of the maximum supported stride. Reuse
            // stack storage instead of allocating a vector for every cell.
            std::array<uint32_t, 128> rim;
            size_t rimCount = 0;
            for (int xx = x; xx < x1; xx += denseTop && z == 0 ? 1 : x1 - x)
                rim[rimCount++] = vertex(xx, z);
            for (int zz = z; zz < z1; zz += denseRight && x1 == r.width() ? 1 : z1 - z)
                rim[rimCount++] = vertex(x1, zz);
            for (int xx = x1; xx > x; xx -= denseBottom && z1 == r.height() ? 1 : x1 - x)
                rim[rimCount++] = vertex(xx, z1);
            for (int zz = z1; zz > z; zz -= denseLeft && x == 0 ? 1 : z1 - z)
                rim[rimCount++] = vertex(x, zz);
            if (x1 - x > 1 && z1 - z > 1) {
                const auto center = vertex((x + x1) / 2, (z + z1) / 2);
                for (size_t i = 0; i < rimCount; ++i)
                    triangle(center, rim[i], rim[(i + 1) % rimCount]);
            } else {
                for (size_t i = 1; i + 1 < rimCount; ++i)
                    triangle(rim[0], rim[i], rim[i + 1]);
            }
            // Temporary water covers cells touching the sea; opaque terrain
            // depth-clips the shoreline. Final per-column water replaces it.
            bool wet = false;
            for (size_t i = 0; i < rimCount; ++i)
                wet |= mesh->opaque[rim[i]].y <= w.seaLevel + 1;
            if (wet && !cuts.hidden.empty() && !w.visiblePartition(r.x()+x,r.y()+z)) wet=false;
            if (wet && w.imported) {
                // An imported ocean is made of actual water blocks. Do not
                // flood sub-sea lava or dry pits while the exact tile streams.
                const int wx = r.x() + (x + x1) / 2, wz = r.y() + (z + z1) / 2;
                wet = w.block(wx, w.seaLevel, wz) == Water;
            }
            const QRect cell(r.x()+x,r.y()+z,x1-x,z1-z);
            if (wet && w.generated && ((w.generated->excludedSea && w.generated->excludedSea->bounds.intersects(cell)) ||
                (w.generated->channels && w.generated->channels->lavaBounds.intersects(cell)))) {
                // The coarse navigation placeholder must not span a dry basin.
                for (int dz=z;dz<z1 && wet;++dz)
                    for (int dx=x;dx<x1;++dx)
                        if (w.seaExcluded(r.x()+dx,r.y()+dz)) {wet=false;break;}
            }
            if (wet) {
                const auto c=w.waterVertex(in.colors.at(Water),r.x()+x,r.y()+z);
                auto v = [&](uint32_t k) {
                    auto p = mesh->opaque[k];
                    const float terrain = p.y - 1.f;
                    p.y = liquidSurface(w.seaLevel);
                    p.nx = 0;
                    p.ny = 1;
                    p.nz = 0;
                    p.r = c.x();
                    p.g = c.y();
                    p.b = c.z();
                    p.a = std::clamp((float(w.seaLevel) - terrain) / 64.f, 0.f, 1.f);
                    return p;
                };
                auto a = v(vertex(x, z)), b = v(vertex(x1, z)), c0 = v(vertex(x1, z1)), d = v(vertex(x, z1));
                // Use whole columns on both sides of a sparse tile seam,
                // including a fully occupied tile bordering a partial one.
                if (sparse) {
                    a.x=d.x=float(r.x()+x);
                    a.z=b.z=float(r.y()+z);
                    b.x=c0.x=float(r.x()+x1+(right && x1==r.width()));
                    c0.z=d.z=float(r.y()+z1+(bottom && z1==r.height()));
                }
                mesh->water.insert(mesh->water.end(), {a, b, c0, a, c0, d});
            }
        }
    }
    mesh->surfaceLighting = lightPlacedSurface(w, r, nullptr, mesh.get(), cancelled);
    if (cancelled && cancelled->load()) return {};
    mesh->lower = {float(r.x()), float(World::MaxY), float(r.y())};
    mesh->upper = {float(r.x() + r.width() + 1), float(World::MinY), float(r.y() + r.height() + 1)};
    for (auto &v : mesh->opaque) {
        auto n = QVector3D(v.nx, v.ny, v.nz).normalized();
        if (n.isNull())
            n = {0, 1, 0};
        v.nx = n.x();
        v.ny = n.y();
        v.nz = n.z();
        mesh->lower.setY(std::min(mesh->lower.y(), v.y));
        mesh->upper.setY(std::max(mesh->upper.y(), v.y));
    }
    if (!mesh->water.empty()) {
        mesh->lower.setY(std::min(mesh->lower.y(), liquidSurface(w.seaLevel)));
        mesh->upper.setY(std::max(mesh->upper.y(), liquidSurface(w.seaLevel)));
    }
    mesh->referenceVertices = mesh->opaque.size();
    cuts.clip(*mesh,w);
    appendExposedSides(*mesh,w,in,r,!cuts.hidden.empty());
    mesh->center = (mesh->lower + mesh->upper) * .5f;
    return mesh;
}
namespace {
void clipHoles(ChunkMesh &mesh, const World &w, const QRect &area, const QRect &exact) {
    bool clipped = false;
    if (w.generated)
        for (const auto &hole : w.generated->surfaceHoles) {
            if (!area.adjusted(-1, -1, 1, 1).intersects(hole) || exact.contains(hole))
                continue;
            if (!clipped && !mesh.beforeHoles)
                mesh.beforeHoles = std::make_shared<const ChunkMesh::SurfaceBase>(
                    ChunkMesh::SurfaceBase{mesh.opaque, mesh.opaqueIndices, mesh.referenceVertices});
            clipped = true;
            cutExactArea(mesh, w, hole);
        }
    if (!clipped)
        mesh.beforeHoles.reset();
    mesh.surfaceCutout = exact;
    if (mesh.opaqueIndices.empty()) {
        mesh.opaque.clear();
        mesh.referenceVertices = 0;
    }
}
} // namespace
MeshPtr refreshPlacementSurface(const World &w, const FarTile &tile, const SurfaceMaterials &materials,
                                const std::set<int> &columns, uint64_t revision, bool colorOnly) {
    if (colorOnly && tile.mesh->surfaceLighting)
        return recolorSurface(w, tile, materials, revision);
    // A new hole through an already extruded rim needs a fresh pre-wall
    // clipping cache. Later changes can reuse that cache directly.
    const bool newRimHole=!colorOnly && !tile.mesh->beforeHoles && tile.mesh->lower.y()==World::MinY &&
        w.generated && std::any_of(w.generated->surfaceHoles.begin(), w.generated->surfaceHoles.end(),
           [&](const auto &hole){return tile.area.adjusted(-1,-1,1,1).intersects(hole);});
    if (!colorOnly && (newRimHole || tile.mesh->surfaceLighting || !tile.mesh->editCutouts.empty()))
        return buildSurfaceMesh(w, tile, materials, revision, 1.f, nullptr,
                                tile.mesh->surfaceCutout, tile.mesh->editCutouts);
    auto mesh = std::make_shared<ChunkMesh>(*tile.mesh);
    mesh->revision = revision;
    const auto r = tile.area;
    if (!colorOnly && mesh->beforeHoles) {
        mesh->opaque = mesh->beforeHoles->vertices;
        mesh->opaqueIndices = mesh->beforeHoles->indices;
        mesh->referenceVertices = mesh->beforeHoles->referenceVertices;
    }
    for (int column : columns) {
        const int x = w.originX + column % w.width, z = w.originZ + column / w.width;
        const auto halo = r.adjusted(-1, -1, 2, 2);
        if (!halo.contains(x, z))
            continue;
        // Border texels repeat the nearest in-world column.
        int x0 = x == w.originX ? std::max(x - 1, halo.left()) : x;
        int z0 = z == w.originZ ? std::max(z - 1, halo.top()) : z;
        int x1 = x == w.originX + w.width - 1 ? halo.right() : x;
        int z1 = z == w.originZ + w.depth - 1 ? halo.bottom() : z;
        for (int tz = z0; tz <= z1; ++tz)
            for (int tx = x0; tx <= x1; ++tx) {
                // Full surface tiles sample generated heights on their one-texel border.
                const bool interior = tx >= r.left() && tx <= r.right() + 1 &&
                                      tz >= r.top() && tz <= r.bottom() + 1;
                const int h = interior && (!w.generated || w.generated->heights.empty()) ? w.heights[column] : w.height(x, z);
                const auto block = overviewMaterial(w,x,z,h);
                auto c = materials.colors.at(block);
                c=w.tintSurface(c,block,x,z);
                const auto color = QColor::fromRgbF(std::clamp(c.x(), 0.f, 1.f),
                                                    std::clamp(c.y(), 0.f, 1.f),
                                                    std::clamp(c.z(), 0.f, 1.f), surfaceAlpha(w, block, x, z, h));
                if (mesh->surfaceColors.width() == 1) {
                    const auto initial = mesh->surfaceColors.pixelColor(0, 0);
                    if (initial == color)
                        continue;
                    mesh->surfaceColors = QImage(r.width() + 3, r.height() + 3, QImage::Format_RGBA8888);
                    if (mesh->surfaceColors.isNull())
                        throw std::bad_alloc();
                    mesh->surfaceColors.fill(initial);
                }
                mesh->surfaceColors.setPixelColor(tx - r.x() + 1, tz - r.y() + 1, color);
            }
    }
    if (colorOnly) return mesh->surfaceColors == tile.mesh->surfaceColors ? tile.mesh : mesh;
    mesh->surfaceGeometry = std::make_shared<const char>(0);
    const auto exact = mesh->surfaceCutout;
    clipHoles(*mesh, w, r, exact);
    if (tile.mesh->beforeHoles)
        appendExposedSides(*mesh,w,materials,r,w.heights.partitions && w.heights.partitions->sparse);
    mesh->lower.setY(World::MaxY);
    mesh->upper.setY(World::MinY);
    for (const auto *part : {&mesh->opaque, &mesh->water})
        for (const auto &v : *part) {
            mesh->lower.setY(std::min(mesh->lower.y(), v.y));
            mesh->upper.setY(std::max(mesh->upper.y(), v.y));
        }
    mesh->center = (mesh->upper + mesh->lower) * .5f;
    return mesh;
}
// Far terrain is a heightfield. Approximate the near-volume light on the
// surface, including a border of adjacent tiles. Alpha zero remains exclusive
// to exposed lava and existing light sources retain their own emission.
static bool lightSurface(const World &w, const QRect &r, QImage &page) {
    const bool imported=w.imported && w.heights.dense;
    const bool generated=w.generated && w.generated->hasMolten && w.generated->channels->lavaBounds.intersects(r.adjusted(-World::LavaReach-2,-World::LavaReach-2,World::LavaReach+2,World::LavaReach+2));
    if ((!imported&&!generated) ||
        std::none_of(w.models.begin(), w.models.end(),
                     [](const auto &model) { return model && model->emission>0; })) return false;
    constexpr int reach = World::LavaReach;
    const QRect area = r.adjusted(-1,-1,2,2);
    const QRect halo = area.adjusted(-reach,-reach,reach,reach)
                           .intersected(QRect(w.originX,w.originZ,w.width,w.depth));
    const int stride = halo.width();
    std::vector<int> queue;
    std::vector<BlockLight> light;
    for (int z = halo.top(); z <= halo.bottom(); ++z)
        for (int x = halo.left(); x <= halo.right(); ++x) {
            const auto *source=generated?w.moltenColumn(x,z):nullptr;
            if(!source) {
                if(!imported)continue;
                const auto &col=w.imported->columns[w.column(x,z)];
                if (!col.count || w.models[w.imported->runs[col.start+col.count-1].block]->emission<=0)
                    continue;
            }
            const int h = w.height(x,z);
            const auto b = overviewMaterial(w,x,z,h);
            if (w.models[b]->emission<=0) continue;
            const int i = (z-halo.top())*stride+x-halo.left();
            if (light.empty()) light.resize(stride*halo.height());
            light[i].hue=BlockLight::tint(w.palette[b].name);
            light[i].level=uint8_t(std::clamp(source ? (reach*source->glow+50)/100 : qRound(reach*w.models[b]->emission),0,reach));
            queue.push_back(i);
        }
    if (queue.empty()) return false;
    auto top = [&](int x, int z) { return visibleHeight(w,x,z,w.height(x,z)); };
    for (size_t head = 0; head < queue.size(); ++head) {
        const int i = queue[head], level = light[i].level;
        if (level <= 1) continue;
        const int x = halo.left()+i%stride, z = halo.top()+i/stride;
        const int y = top(x,z);
        auto spread = [&](int j, int xx, int zz) {
            if (light[j].level >= level-1) return;
            const int next = level-1-std::abs(top(xx,zz)-y);
            if (next > light[j].level) {
                light[j] = {uint8_t(next),light[i].hue};
                queue.push_back(j);
            }
        };
        if (x > halo.left()) spread(i-1,x-1,z);
        if (x < halo.right()) spread(i+1,x+1,z);
        if (z > halo.top()) spread(i-stride,x,z-1);
        if (z < halo.bottom()) spread(i+stride,x,z+1);
    }
    bool changed = false;
    for (int z = 0; z < page.height(); ++z)
        for (int x = 0; x < page.width(); ++x) {
            const int wx = std::clamp(area.left()+x,halo.left(),halo.right());
            const int wz = std::clamp(area.top()+z,halo.top(),halo.bottom());
            const auto lamp = light[(wz-halo.top())*stride+wx-halo.left()];
            const int level=lamp.level;
            if (!level || level == reach) continue;
            const auto c = page.pixelColor(x,z);
            if (c.alpha() != 255) continue;
            const int h = w.height(wx,wz);
            if (overviewMaterial(w,wx,wz,h) == Water || w.blockAtHeight(wx,h+1,wz,h) == Water) continue;
            const float t = float(level*level)/(reach*reach);
            const auto tint=lamp.color();
            auto lit=[&](float channel,float hue){return std::clamp(channel*(1+(1.65f*hue-1.f)*t),0.f,1.f);};
            page.setPixelColor(x,z,QColor::fromRgbF(lit(c.redF(),tint.x()),lit(c.greenF(),tint.y()),
                                                     lit(c.blueF(),tint.z()),1-.51f*t));
            changed = true;
        }
    return changed;
}
static QImage surfaceColorPage(const World &w, const FarTile &tile, const SurfaceMaterials &in,
                               const SurfaceGrid *grid, const std::atomic_bool *cancelled,
                               bool &lit, SurfaceGrid *molten = nullptr) {
    const auto r = tile.area;
    QImage colors;
    // Color is independent of adaptive topology: a one-column painted feature
    // must remain visible even when the terrain there is a single flat triangle.
    const int colorWidth = r.width() + 3, colorHeight = r.height() + 3;
    colors = QImage(colorWidth, colorHeight, QImage::Format_RGBA8888);
    if (colors.isNull())
        throw std::bad_alloc();
    bool uniformColor = true;
    const bool elevated=w.imported || (w.generated && w.generated->hasMolten &&
                        w.generated->channels->lavaBounds.intersects(r.adjusted(-1,-1,2,2)));
    QColor firstColor;
    for (int z = -1; z <= r.height() + 1; ++z) {
        if (cancelled && cancelled->load())
            return {};
        for (int x = -1; x <= r.width() + 1; ++x) {
            const int wx = std::clamp(r.x() + x, w.originX, w.originX + w.width - 1);
            const int wz = std::clamp(r.y() + z, w.originZ, w.originZ + w.depth - 1);
            const int h = x >= 0 && x <= r.width() && z >= 0 && z <= r.height()
                              ? (grid ? int(grid->heights[z * (tile.step + 1) + x]) - 1 : w.height(wx,wz))
                              : w.height(wx, wz);
            const auto block = elevated?overviewMaterial(w,wx,wz,h):w.blockAtHeight(wx,h,wz,h);
            if (elevated && molten && grid && x >= 0 && x <= r.width() && z >= 0 && z <= r.height() &&
                w.palette[block].name == "minecraft:lava") {
                const int top = visibleHeight(w, wx, wz, h);
                if (top != h) {
                    // Allocate a second grid only for tiles that contain exposed lava.
                    if (molten->heights.empty()) *molten = *grid;
                    // The padded strip repeats the real edge samples.
                    const float level = freeLiquidTop(w, w.blockAtHeight(wx,top+1,wz,h)) ? liquidSurface(top) : float(top + 1);
                    const int lastX = x == r.width() ? tile.step : x;
                    const int lastZ = z == r.height() ? tile.step : z;
                    for (int zz = z; zz <= lastZ; ++zz)
                        for (int xx = x; xx <= lastX; ++xx)
                            molten->heights[zz * (tile.step + 1) + xx] = level;
                }
            }
            auto c = in.colors.at(block);
            c=w.tintSurface(c,block,wx,wz);
            // Holes/non-heightfield geometry remain a separately labelled R2
            // task. Do not make whole triangles disappear because one texel is air.
            const auto color = QColor::fromRgbF(std::clamp(c.x(), 0.f, 1.f), std::clamp(c.y(), 0.f, 1.f),
                                                std::clamp(c.z(), 0.f, 1.f), surfaceAlpha(w, block, wx, wz, h));
            if (x == -1 && z == -1)
                firstColor = color;
            uniformColor = uniformColor && color == firstColor;
            colors.setPixelColor(x + 1, z + 1, color);
        }
    }
    lit = lightPlacedSurface(w, r, &colors, nullptr, cancelled);
    if (cancelled && cancelled->load()) return {};
    lit |= lightSurface(w, r, colors);
    if (lit) uniformColor = false;
    // Flat grass/sand regions must not consume four bytes per column over an
    // entire 8K/16K map. A uniform page is represented exactly by one texel.
    if (uniformColor) {
        colors = QImage(1, 1, QImage::Format_RGBA8888);
        colors.fill(firstColor);
    }
    return colors;
}
MeshPtr recolorSurface(const World &w, const FarTile &tile, const SurfaceMaterials &in, uint64_t revision,
                       const std::atomic_bool *cancelled) {
    bool lit = false;
    auto page = surfaceColorPage(w, tile, in, nullptr, cancelled, lit);
    if (page.isNull()) return {};
    if (page == tile.mesh->surfaceColors && lit == tile.mesh->surfaceLighting) return tile.mesh;
    auto mesh = std::make_shared<ChunkMesh>(*tile.mesh);
    mesh->surfaceColors = std::move(page);
    mesh->surfaceLighting = lit;
    mesh->revision = revision;
    return mesh;
}
MeshPtr buildSurfaceMesh(const World &w, const FarTile &tile, const SurfaceMaterials &in, uint64_t revision,
                         float tolerance, const std::atomic_bool *cancelled, const QRect &exactArea,
                         const std::vector<QRect> &editCutouts) {
    const auto r = tile.area;
    const int n = tile.step, side = n + 1;
    const PartitionCuts cuts(w,r);
    if (cancelled && cancelled->load()) return {};
    if (cuts.empty) {
        auto blank = std::make_shared<ChunkMesh>();
        blank->revision=revision;
        blank->surfaceCutout=exactArea;
        blank->editCutouts=editCutouts;
        blank->provisional=tolerance>1.f;
        cuts.setEmpty(*blank,r);
        return blank;
    }
    SurfaceGrid grid{n, std::vector<float>(size_t(side) * side)};
    grid.clipWidth = r.width();
    grid.clipDepth = r.height();
    auto sourceHeight = [&](int x, int z) {
        x = std::clamp(x, w.originX, w.originX + w.width - 1);
        z = std::clamp(z, w.originZ, w.originZ + w.depth - 1);
        return displayHeight(w, x, z, w.height(x, z));
    };
    // Discard nonintersecting instances in this worker's immutable copy, without
    // changing their ordering or the authoritative world. This is a bound test,
    // never a sparse sampling shortcut.
    auto heights = w.heights;
    std::erase_if(heights.instances, [&](const TerrainInstance &i) {
        return !i.enabled || !i.bounds().intersects(QRectF(r.adjusted(-2, -2, 3, 3)));
    });
    for (int z = 0; z <= n; ++z) {
        if (cancelled && cancelled->load())
            return {};
        for (int x = 0; x <= n; ++x) {
            const int wx = r.x() + std::min(x, r.width()), wz = r.y() + std::min(z, r.height());
            const int column = w.column(wx, wz);
            if (w.generated && !w.generated->heights.empty()) {
                const auto it = w.generated->heights.find(column);
                if (it != w.generated->heights.end()) {
                    grid.heights[size_t(z) * side + x] = float(it->second + 1);
                    continue;
                }
            }
            grid.heights[size_t(z) * side + x] = float(heights[column] + 1);
        }
    }
    auto mesh = std::make_shared<ChunkMesh>();
    SurfaceGrid molten;
    mesh->surfaceColors = surfaceColorPage(w, tile, in, &grid, cancelled, mesh->surfaceLighting, &molten);
    if (mesh->surfaceColors.isNull()) return {};
    const auto &display = molten.heights.empty() ? grid : molten;
    const auto topology = triangulateSurface(display, tolerance);
    if (cancelled && cancelled->load())
        return {};
    mesh->revision = revision;
    const int chunksWide = (r.width() + 15) / 16;
    mesh->terrainRanges.resize(chunksWide * ((r.height() + 15) / 16));
    for (int z = 0; z < r.height(); ++z)
        for (int x = 0; x < r.width(); ++x) {
            if (!cuts.hidden.empty() && !w.visiblePartition(r.x()+x,r.y()+z)) continue;
            auto &range = mesh->terrainRanges[(z / 16) * chunksWide + x / 16];
            const auto y = short(grid.heights[z * side + x]);
            range.low = std::min(range.low, y);
            range.high = std::max(range.high, short(std::ceil(display.heights[z * side + x])));
        }
    mesh->provisional = tolerance > 1.f;
    mesh->surfaceError = topology.certifiedError;
    mesh->sampleCount = uint64_t(r.width() + 1) * (r.height() + 1);
    const int colorWidth = r.width() + 3, colorHeight = r.height() + 3;
    mesh->surfaceGeometry = std::make_shared<const char>(0);
    std::vector<int32_t> ids(grid.heights.size(), -1);
    auto vertex = [&](int x, int z) -> uint32_t {
        x = std::min(x, r.width());
        z = std::min(z, r.height());
        const int index = z * side + x;
        auto &id = ids[index];
        if (id >= 0)
            return uint32_t(id);
        id = int32_t(mesh->opaque.size());
        const int wx = r.x() + x, wz = r.y() + z;
        const float h = display.heights[index];
        auto at = [&](int xx, int zz) {
            if (xx >= 0 && zz >= 0 && xx <= r.width() && zz <= r.height())
                return display.heights[zz * side + xx];
            return sourceHeight(r.x() + xx, r.y() + zz);
        };
        auto normal = QVector3D(at(x - 1, z) - at(x + 1, z), 2, at(x, z - 1) - at(x, z + 1)).normalized();
        mesh->opaque.push_back({wx + .5f, h, wz + .5f, normal.x(), normal.y(), normal.z(), 1, 1, 1, Vertex::SurfacePage,
                                (x + 1.5f) / colorWidth, (z + 1.5f) / colorHeight});
        return uint32_t(id);
    };
    for (size_t i = 0; i < topology.indices.size(); i += 3) {
        uint32_t a = vertex(topology.indices[i] % side, topology.indices[i] / side);
        uint32_t b = vertex(topology.indices[i + 1] % side, topology.indices[i + 1] / side);
        uint32_t c = vertex(topology.indices[i + 2] % side, topology.indices[i + 2] / side);
        const auto &pa = mesh->opaque[a], &pb = mesh->opaque[b], &pc = mesh->opaque[c];
        if ((pb.x - pa.x) * (pc.z - pa.z) != (pb.z - pa.z) * (pc.x - pa.x))
            mesh->opaqueIndices.insert(mesh->opaqueIndices.end(), {a, b, c});
    }
    // Extend the outermost column centres by half a block, keeping height fixed.
    // The final perimeter below follows the clipped half-column strips.
    auto strip = [&](int x0, int z0, int x1, int z1, float dx, float dz) {
        const auto a = vertex(x0, z0), b = vertex(x1, z1);
        auto p = mesh->opaque[a], q = mesh->opaque[b];
        p.x += dx;
        p.z += dz;
        p.u += dx / colorWidth;
        p.v += dz / colorHeight;
        q.x += dx;
        q.z += dz;
        q.u += dx / colorWidth;
        q.v += dz / colorHeight;
        uint32_t c = uint32_t(mesh->opaque.size());
        mesh->opaque.push_back(p);
        mesh->opaque.push_back(q);
        mesh->opaqueIndices.insert(mesh->opaqueIndices.end(), {a, b, c + 1, a, c + 1, c});
    };
    if (r.x() == w.originX)
        for (int z = 0; z < r.height(); ++z)
            strip(0, z, 0, z + 1, -.5f, 0);
    if (r.x() + r.width() == w.originX + w.width - 1)
        for (int z = 0; z < r.height(); ++z)
            strip(r.width(), z, r.width(), z + 1, .5f, 0);
    if (r.y() == w.originZ)
        for (int x = 0; x < r.width(); ++x)
            strip(x, 0, x + 1, 0, 0, -.5f);
    if (r.y() + r.height() == w.originZ + w.depth - 1)
        for (int x = 0; x < r.width(); ++x)
            strip(x, r.height(), x + 1, r.height(), 0, .5f);
    for (int z : {0, r.height()})
        for (int x : {0, r.width()}) {
            int wx = r.x() + x, wz = r.y() + z;
            if ((wx != w.originX && wx != w.originX + w.width - 1) ||
                (wz != w.originZ && wz != w.originZ + w.depth - 1))
                continue;
            const auto base = mesh->opaque[vertex(x, z)];
            const float dx = wx == w.originX ? -.5f : .5f, dz = wz == w.originZ ? -.5f : .5f;
            uint32_t a = uint32_t(mesh->opaque.size());
            for (auto offset : {QPointF(0, 0), QPointF(dx, 0), QPointF(dx, dz), QPointF(0, dz)}) {
                auto p = base;
                p.x += float(offset.x());
                p.z += float(offset.y());
                p.u += float(offset.x()) / colorWidth;
                p.v += float(offset.y()) / colorHeight;
                mesh->opaque.push_back(p);
            }
            mesh->opaqueIndices.insert(mesh->opaqueIndices.end(), {a, a + 1, a + 2, a, a + 2, a + 3});
        }
    mesh->referenceVertices=mesh->opaque.size();
    cuts.clip(*mesh,w);
    cutExactArea(*mesh, w, exactArea);
    const auto referenceVertices = mesh->referenceVertices;
    for (const auto &area : editCutouts) cutExactArea(*mesh, w, area);
    mesh->surfaceCutout = exactArea;
    mesh->editCutouts = editCutouts;
    clipHoles(*mesh, w, tile.area, exactArea);
    appendExposedSides(*mesh,w,in,r,!cuts.hidden.empty());
    mesh->referenceVertices = std::min(referenceVertices, mesh->opaque.size());
    if (!appendSeaSurface(*mesh, w, tile, grid, in.colors.at(Water), exactArea, cancelled, editCutouts))
        return {};
    mesh->lower = {float(r.x()), float(World::MaxY), float(r.y())};
    mesh->upper = {float(r.x() + r.width() + 1), float(World::MinY), float(r.y() + r.height() + 1)};
    for (const auto *vertices : {&mesh->opaque, &mesh->water})
        for (const auto &v : *vertices) {
            mesh->lower.setY(std::min(mesh->lower.y(), v.y));
            mesh->upper.setY(std::max(mesh->upper.y(), v.y));
        }
    mesh->center = (mesh->lower + mesh->upper) * .5f;
    return mesh;
}
} // namespace wb
