#include "core/TerrainSurface.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <stdexcept>

namespace {
int checks = 0;
void check(bool ok, const char *text) {
    ++checks;
    if (!ok)
        throw std::runtime_error(text);
}
// Independent reference evaluator: cell diagonal/parity, not RTIN recursion.
double reference(const wb::SurfaceGrid &g, double x, double z) {
    const int side = g.size + 1, ix = std::min(g.size - 1, int(x)), iz = std::min(g.size - 1, int(z));
    const double u = x - ix, v = z - iz, a = g.heights[iz * side + ix], b = g.heights[iz * side + ix + 1],
                 c = g.heights[(iz + 1) * side + ix], d = g.heights[(iz + 1) * side + ix + 1];
    if (((ix + iz) & 1) == 0)
        return v <= u ? a + (b - a) * u + (d - b) * v : a + (d - c) * u + (c - a) * v;
    return u + v <= 1 ? a + (b - a) * u + (c - a) * v : d + (c - d) * (1 - u) + (b - d) * (1 - v);
}
double residual(const wb::SurfaceGrid &g, const wb::SurfaceTopology &mesh, int subsamples = 4) {
    const int n = g.size, side = n + 1;
    std::vector<bool> covered(size_t(n * subsamples + 1) * (n * subsamples + 1));
    double worst = 0, totalArea = 0;
    std::map<std::pair<uint32_t, uint32_t>, int> edges;
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        auto a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
        for (auto e : {std::pair(a, b), std::pair(b, c), std::pair(c, a)}) {
            if (e.first > e.second)
                std::swap(e.first, e.second);
            ++edges[e];
        }
        const double ax = a % side, az = a / side, bx = b % side, bz = b / side, cx = c % side, cz = c / side;
        const double determinant = (bz - cz) * (ax - cx) + (cx - bx) * (az - cz);
        check(determinant != 0, "nondegenerate triangle");
        totalArea += std::abs(determinant) * .5;
        for (int zz = int(std::min({az, bz, cz}) * subsamples);
             zz <= int(std::max({az, bz, cz}) * subsamples); ++zz)
            for (int xx = int(std::min({ax, bx, cx}) * subsamples);
                 xx <= int(std::max({ax, bx, cx}) * subsamples); ++xx) {
                double x = double(xx) / subsamples, z = double(zz) / subsamples;
                double u = ((bz - cz) * (x - cx) + (cx - bx) * (z - cz)) / determinant;
                double v = ((cz - az) * (x - cx) + (ax - cx) * (z - cz)) / determinant;
                if (u < -1e-8 || v < -1e-8 || u + v > 1 + 1e-8)
                    continue;
                double predicted = u * g.heights[a] + v * g.heights[b] + (1 - u - v) * g.heights[c];
                worst = std::max(worst, std::abs(predicted - reference(g, x, z)));
                covered[size_t(zz) * (n * subsamples + 1) + xx] = true;
            }
    }
    check(std::abs(totalArea - n * n) < 1e-6, "complete area with no overlap");
    check(std::all_of(covered.begin(), covered.end(), [](bool b) { return b; }),
          "every independent sample covered");
    for (auto [e, count] : edges) {
        int ax = e.first % side, az = e.first / side, bx = e.second % side, bz = e.second / side;
        const bool boundary = (ax == bx && (ax == 0 || ax == n)) || (az == bz && (az == 0 || az == n));
        check(count == (boundary ? 1 : 2), "conforming mesh has shared internal edges");
    }
    return worst;
}
} // namespace
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        QJsonArray reports;
        {
            auto sparse=wb::World::create({32,7,0,12,0,true,32});
            auto region=[](QString id,int x,bool unloaded=false) {
                return QJsonObject{{"id",id},{"x",x},{"z",-16},{"width",32},{"depth",32},{"unloaded",unloaded}};
            };
            QJsonObject layout{{"outside","void"},{"regions",QJsonArray{region("a",-16),
                region("b",48),region("hidden",80,true),region("c",368)}}};
            QString error;
            check(sparse.applyLayout(layout,error),"setup partitioned surface");
            const auto colors=wb::surfaceMaterials(sparse);
            const auto pages=wb::planSurfaceTiles(sparse,128);
            check(pages.size()>=3,"sparse layout keeps dense patch indices");
            for (bool interactive : {false,true}) {
                auto make=[&](const auto &tile) {
                    return interactive ? wb::buildInteractiveSurfaceMesh(sparse,tile,colors,7,nullptr,32)
                                       : wb::buildSurfaceMesh(sparse,tile,colors,7);
                };
                const auto mixed=make(pages.front());
                check(mixed && !mixed->opaqueIndices.empty() && mixed->water.empty(),"sparse patch is renderable");
                double area=0;
                for (size_t i=0;i<mixed->opaqueIndices.size();i+=3) {
                    const auto &a=mixed->opaque.at(mixed->opaqueIndices[i]);
                    const auto &b=mixed->opaque.at(mixed->opaqueIndices[i+1]);
                    const auto &c=mixed->opaque.at(mixed->opaqueIndices[i+2]);
                    const double size=std::abs((b.x-a.x)*(c.z-a.z)-(b.z-a.z)*(c.x-a.x))*.5;
                    area+=size;
                    if (size>1.e-6)
                        check((std::max({a.x,b.x,c.x})<=16.001f || std::min({a.x,b.x,c.x})>=47.999f)
                              && std::max({a.x,b.x,c.x})<=80.001f,"triangles never span gap or unloaded region");
                }
                check(std::abs(area-2*32*32)<.02,"mixed tile preserves surface area");
                const auto hole=make(pages[1]);
                check(hole && !hole->sampleCount && hole->opaque.empty() && hole->water.empty(),
                      "void tile skips height samples and geometry");
                layout["outside"]="ocean";
                check(sparse.applyLayout(layout,error),"ocean gap preview");
                const auto water=make(pages[1]);
                check(water && !water->sampleCount && water->water.empty(),
                      "export ocean does not turn empty editor tiles into a mirror");
                const auto mixedWater=make(pages.front());
                check(mixedWater && mixedWater->water.empty(),"no exterior mirror in dry or unloaded partitions");
                layout["outside"]="void";
                check(sparse.applyLayout(layout,error),"restore void preview");
            }
        }
        {
            auto islands=wb::World::create({128,7,0,12,0,true,128});
            auto island=[](const char *id,int pos) {
                return QJsonObject{{"id",id},{"x",pos},{"z",pos},{"width",64},{"depth",64}};
            };
            QString error;
            check(islands.applyLayout({{"outside","void"},{"regions",QJsonArray{
                island("nw",-192),island("se",-64)}}},error),"diagonal islands");
            const auto colors=wb::surfaceMaterials(islands);
            for (const auto &tile:wb::planSurfaceTiles(islands,256)) {
                for (bool interactive:{false,true}) {
                    const auto mesh=interactive ? wb::buildInteractiveSurfaceMesh(islands,tile,colors,7,nullptr,16)
                                                : wb::buildSurfaceMesh(islands,tile,colors,7);
                    for (auto index:mesh->opaqueIndices) {
                        const auto &v=mesh->opaque.at(index);
                        check((v.x<=-127.999f && v.z<=-127.999f) || (v.x>=-64.001f && v.z>=-64.001f),
                              "no surface or side wall between diagonal islands");
                    }
                }
            }
        }
        {
            // Independently integrate every vertical triangle, split by
            // outward normal. A missing, doubled or internal span changes the
            // area or its visibility on one of the two sides.
            auto w=wb::World::create({128,7,-30,24,0,true,128});
            auto region=[](const char *id,int x,int z,int width,int depth,bool unloaded=false){
                return QJsonObject{{"id",id},{"x",x},{"z",z},{"width",width},{"depth",depth},{"unloaded",unloaded}};
            };
            QString error;
            check(w.applyLayout({{"outside","void"},{"regions",QJsonArray{
                region("north",-128,-128,256,64),region("south",-128,64,256,64),
                region("west",-128,-64,64,128),region("east",64,-64,64,128),
                region("unloaded",-64,-64,128,128,true),region("remote",192,64,32,32)}}},error),
                "island and unloaded hole");
            const auto colors=wb::surfaceMaterials(w);
            const auto tiles=wb::planSurfaceTiles(w,128);
            const QRect exact(-128,-128,80,48), edit(112,80,16,32);
            for(int mode:{0,1,2}) {
                double measured[4]={}, expected[4]={};
                auto ready=[&](int x,int z) {
                    return mode==2 && (exact.contains(x,z) || edit.contains(x,z));
                };
                for(int z=w.originZ;z<w.originZ+w.depth;++z)
                    for(int x=w.originX;x<w.originX+w.width;++x) {
                        if(!w.visiblePartition(x,z) || ready(x,z))continue;
                        for(int side=0;side<4;++side)
                            if(!w.visiblePartition(x+(side==1)-(side==0),z+(side==3)-(side==2)))
                                expected[side]+=w.height(x,z)+1-wb::World::MinY;
                    }
                for(const auto &tile:tiles) {
                    const auto mesh=mode==0 ? wb::buildInteractiveSurfaceMesh(w,tile,colors,1,nullptr,32)
                                            : wb::buildSurfaceMesh(w,tile,colors,2,1.f,nullptr,
                                                  mode==2?exact:QRect{},mode==2?std::vector<QRect>{edit}:std::vector<QRect>{});
                    for(size_t i=0;i<mesh->opaqueIndices.size();i+=3) {
                        const auto &a=mesh->opaque[mesh->opaqueIndices[i]], &b=mesh->opaque[mesh->opaqueIndices[i+1]],
                                   &c=mesh->opaque[mesh->opaqueIndices[i+2]];
                        if (a.ny || b.ny || c.ny)continue;
                        const auto n=QVector3D::crossProduct({b.x-a.x,b.y-a.y,b.z-a.z},{c.x-a.x,c.y-a.y,c.z-a.z});
                        if(n.lengthSquared()==0)continue; // equal-height exact transition
                        const int side=a.nx<0?0:a.nx>0?1:a.nz<0?2:3;
                        const float x=(a.x+b.x+c.x)/3,z=(a.z+b.z+c.z)/3;
                        const int innerX=int(std::floor(x-a.nx*.25f)),innerZ=int(std::floor(z-a.nz*.25f));
                        check(w.visiblePartition(innerX,innerZ) && !ready(innerX,innerZ) &&
                              !w.visiblePartition(innerX+int(a.nx),innerZ+int(a.nz)),
                              "walls only along unclaimed exterior boundaries");
                        check(n.x()*a.nx+n.z()*a.nz>0 && a.a==1 && a.u<0 && mesh->lower.y()==wb::World::MinY,
                              "exterior faces point outward, use solid materials and expand culling bounds");
                        measured[side]+=.5*n.length();
                    }
                }
                for(int side=0;side<4;++side) {
                    if(std::abs(measured[side]-expected[side])>.01)
                        std::cerr<<"wall mode "<<mode<<" side "<<side<<" area "<<measured[side]<<" expected "<<expected[side]<<'\n';
                    check(std::abs(measured[side]-expected[side])<.01,"all exterior walls are drawn once");
                }
            }
        }
        for (int fixture = 0; fixture < 10; ++fixture) {
            const int n = 32;
            wb::SurfaceGrid g{n, std::vector<float>((n + 1) * (n + 1))};
            for (int z = 0; z <= n; ++z)
                for (int x = 0; x <= n; ++x) {
                    double h = 30;
                    switch (fixture) {
                    case 0:
                        h += x * .5 + z * .25;
                        break;
                    case 1:
                        h += (x == 7 && z == 13) ? 80 : 0;
                        break;
                    case 2:
                        h -= ((x == 21 && z == 9) ? 60 : 0);
                        break;
                    case 3:
                        h += std::min(80., 3 * std::abs(x - 12 - .45 * z));
                        break;
                    case 4:
                        h += 60 * std::exp(-std::pow((x - 8 - .3 * z) / 2, 2));
                        break;
                    case 5:
                        h += x >= 15 ? 100 : 0;
                        break;
                    case 6:
                        h += std::floor(x / 3.) * 4;
                        break;
                    case 7:
                        h += 18 * std::sin(x * .7) * std::cos(z * .31);
                        break;
                    case 8:
                        h += ((x * 92821 + z * 68917 + x * z * 1171) % 97) - 48;
                        break;
                    case 9: {
                        uint32_t value = uint32_t(x * 7987 + z * 3191 + 1);
                        value ^= value << 13;
                        value ^= value >> 17;
                        value ^= value << 5;
                        h += int(value % 137) - 68;
                        break;
                    }
                    }
                    g.heights[z * (n + 1) + x] = float(h);
                }
            for (float tolerance : {0.f, .5f, 1.f, 4.f}) {
                QElapsedTimer timer;
                timer.start();
                auto mesh = wb::triangulateSurface(g, tolerance);
                const double error = residual(g, mesh);
                check(error <= tolerance + 1e-5, "independent residual respects requested tolerance");
                check(error <= mesh.certifiedError + 1e-5, "reported bound contains independent residual");
                check(mesh.certifiedError <= tolerance, "certified bound respects tolerance");
                auto full = wb::triangulateSurface(g, 0);
                check(mesh.indices.size() <= full.indices.size(),
                      "adaptive geometry does not exceed reference");
                wb::SurfaceGrid regular{n / 4, std::vector<float>((n / 4 + 1) * (n / 4 + 1))};
                for (int z = 0; z <= n / 4; ++z)
                    for (int x = 0; x <= n / 4; ++x)
                        regular.heights[z * (n / 4 + 1) + x] = g.heights[z * 4 * (n + 1) + x * 4];
                double regularResidual = 0;
                for (int z = 0; z <= n * 4; ++z)
                    for (int x = 0; x <= n * 4; ++x)
                        regularResidual =
                            std::max(regularResidual, std::abs(reference(g, x / 4., z / 4.) -
                                                               reference(regular, x / 16., z / 16.)));
                if (fixture == 1)
                    check(regularResidual == 80, "coarse regular comparison loses off-grid narrow peak");
                reports.append(QJsonObject{{"fixture", fixture},
                                           {"tolerance", tolerance},
                                           {"residual", error},
                                           {"bound", mesh.certifiedError},
                                           {"triangles", int(mesh.indices.size() / 3)},
                                           {"reference_triangles", 2 * n * n},
                                           {"zero_error_adaptive_triangles", int(full.indices.size() / 3)},
                                           {"regular_step4_triangles", 2 * (n / 4) * (n / 4)},
                                           {"regular_step4_residual", regularResidual},
                                           {"test_ms", double(timer.elapsed())}});
            }
        }
        {
            // Sparse footprint straddles both a dense-to-mixed patch boundary
            // and a partial last tile. Test every water triangle, including
            // the temporary drag plane submitted to Qt and Wicked.
            auto islands=wb::World::create({32,7,12,-12,0,true,32});
            auto island=[](QString id,int x,int width,bool hidden=false) {
                return QJsonObject{{"id",id},{"x",x},{"z",-32},{"width",width},{"depth",64},{"unloaded",hidden}};
            };
            QJsonObject layout{{"outside","ocean"},{"regions",QJsonArray{island("west",-160,160),
                island("hidden",32,32,true),island("east",128,32)}}};
            QString error;
            check(islands.applyLayout(layout,error),"isolated sea fixture");
            const auto palette=wb::surfaceMaterials(islands);
            const auto pages=wb::planSurfaceTiles(islands,128);
            wb::MeshScene scene;
            scene.worldArea={islands.originX,islands.originZ,islands.width,islands.depth};
            scene.partitions=islands.heights.partitions;
            const auto exact=QRect(-16,-16,64,32);
            for (int mode=0;mode<3;++mode) {
                double area=0;
                auto verify=[&](const wb::MeshPtr &mesh) {
                    check(mesh && mesh->water.size()%3==0,"complete sparse water triangles");
                    for (size_t i=0;i<mesh->water.size();i+=3) {
                        const auto &a=mesh->water[i],&b=mesh->water[i+1],&c=mesh->water[i+2];
                        if (a.ny<.5f) continue;
                        const float x0=std::min({a.x,b.x,c.x}),x1=std::max({a.x,b.x,c.x});
                        check((x0>=-160 && x1<=0) || (x0>=128 && x1<=160),
                              "sea reflection never extends across gaps or hidden partitions");
                        check(a.y==(mode==0?18.875f:12.875f) && b.y==a.y && c.y==a.y,
                              "all islands share the active liquid surface height");
                        area+=std::abs((b.x-a.x)*(c.z-a.z)-(b.z-a.z)*(c.x-a.x))*.5;
                    }
                };
                if (!mode) verify(wb::buildSeaPreview(scene,18.875f));
                if (mode==1) for (const auto &page:pages)
                    verify(wb::buildInteractiveSurfaceMesh(islands,page,palette,5,nullptr,32));
                if (mode==2) {
                    for (const auto &page:pages)
                        verify(wb::buildSurfaceMesh(islands,page,palette,6,.5f,nullptr,exact));
                    for (int x=-1;x<3;++x) for (int z=-1;z<1;++z)
                        verify(wb::buildChunkMesh(islands,x,z,6));
                }
                check(area==192.*64,"no missing or doubled water across dense, mixed and exact seams");
            }
            layout["regions"]=QJsonArray{island("west",-160,160,true),island("hidden",32,32,true),island("east",128,32,true)};
            check(islands.applyLayout(layout,error),"all islands unloaded");
            scene.partitions=islands.heights.partitions;
            check(wb::buildSeaPreview(scene,18.875f)->water.empty(),"all-hidden snapshot suppresses preview");
        }
        auto world = wb::World::create({257, 7, -60, 24, 0, true, 193});
        world.heights.restoreDelta(world.heights.activeLayer, world.column(0, 0), 80);
        const auto in = wb::surfaceMaterials(world);
        wb::SurfaceGrid completeReference{256, std::vector<float>(257 * 257)};
        for (int z = 0; z <= 256; ++z)
            for (int x = 0; x <= 256; ++x)
                completeReference.heights[z * 257 + x] =
                    float(world.height(world.originX + x, world.originZ + std::min(z, world.depth - 1)) + 1);
        auto tiles = wb::planSurfaceTiles(world, 128);
        std::map<std::pair<float, float>, float> positions;
        size_t reused = 0;
        double area = 0;
        for (const auto &tile : tiles) {
            auto mesh = wb::buildSurfaceMesh(world, tile, in, 1);
            for (auto p : mesh->opaque) {
                if (!p.ny) {
                    check(p.x==world.originX || p.x==world.originX+world.width ||
                          p.z==world.originZ || p.z==world.originZ+world.depth,"vertical vertices on world perimeter");
                    continue;
                }
                auto [it, inserted] = positions.emplace(std::pair(p.x, p.z), p.y);
                if (!inserted) {
                    ++reused;
                    check(it->second == p.y, "shared patch samples are identical");
                }
                check(p.x >= world.originX && p.x <= world.originX + world.width && p.z >= world.originZ &&
                          p.z <= world.originZ + world.depth,
                      "rectangular geometry remains in map");
            }
            for (size_t i = 0; i < mesh->opaqueIndices.size(); i += 3) {
                auto a = mesh->opaque[mesh->opaqueIndices[i]], b = mesh->opaque[mesh->opaqueIndices[i + 1]],
                     c = mesh->opaque[mesh->opaqueIndices[i + 2]];
                double d = (b.x - a.x) * (c.z - a.z) - (b.z - a.z) * (c.x - a.x);
                if (!a.ny && !b.ny && !c.ny) {
                    check(d==0 && std::max({a.y,b.y,c.y})>std::min({a.y,b.y,c.y}),
                          "exterior triangles have height and zero XZ footprint");
                    continue;
                }
                check(d != 0, "cropped triangles have nonzero area");
                area += std::abs(d) * .5;
                // Independent quarter-cell checks on the actual world-space
                // mesh include the cropped rectangular patch, not just topology.
                int x0 = std::max(0, int(std::ceil((std::min({a.x, b.x, c.x}) - world.originX - .5f) * 2)));
                int x1 = std::min((world.width - 1) * 2,
                                  int(std::floor((std::max({a.x, b.x, c.x}) - world.originX - .5f) * 2)));
                int z0 = std::max(0, int(std::ceil((std::min({a.z, b.z, c.z}) - world.originZ - .5f) * 2)));
                int z1 = std::min((world.depth - 1) * 2,
                                  int(std::floor((std::max({a.z, b.z, c.z}) - world.originZ - .5f) * 2)));
                for (int iz = z0; iz <= z1; ++iz)
                    for (int ix = x0; ix <= x1; ++ix) {
                        double x = world.originX + .5 + ix * .5, z = world.originZ + .5 + iz * .5;
                        double u = ((b.z - c.z) * (x - c.x) + (c.x - b.x) * (z - c.z)) / d;
                        double v = ((c.z - a.z) * (x - c.x) + (a.x - c.x) * (z - c.z)) / d;
                        if (u < -1e-8 || v < -1e-8 || u + v > 1 + 1e-8)
                            continue;
                        const double height = u * a.y + v * b.y + (1 - u - v) * c.y;
                        check(std::abs(height - reference(completeReference, ix * .5, iz * .5)) <= .50001,
                              "rectangular world-space residual respects reference");
                    }
            }
        }
        check(reused > 128, "patch seam has complete shared samples");
        check(area == double(world.width) * world.depth,
              "rectangular map and half-cell border covered exactly");
        check(positions.at({.5f, .5f}) == 105, "one-column spike remains at column centre");
        // Independently measure the XZ coverage after local voxel replacement.
        // Vertical transition faces contribute zero projected area. The two
        // representations must neither overlap inside the cutout nor leave holes.
        const QRect worldArea(world.originX, world.originZ, world.width, world.depth);
        for (const QRect cutout : {QRect(-32, -16, 96, 64), QRect(-17, -33, 144, 144),
                                   QRect(world.originX, world.originZ, 144, 144), worldArea}) {
            double visibleArea = 0;
            for (const auto &tile : tiles) {
                const auto clipped = wb::buildSurfaceMesh(world, tile, in, 7, 1.f, nullptr, cutout);
                for (size_t i = 0; i < clipped->opaqueIndices.size(); i += 3) {
                    const auto a = clipped->opaque[clipped->opaqueIndices[i]],
                               b = clipped->opaque[clipped->opaqueIndices[i + 1]],
                               c = clipped->opaque[clipped->opaqueIndices[i + 2]];
                    const double area2 = double(b.x - a.x) * (c.z - a.z) - double(b.z - a.z) * (c.x - a.x);
                    visibleArea += std::abs(area2) * .5;
                    if (std::abs(area2) > .000001) {
                        const double x = (double(a.x) + b.x + c.x) / 3, z = (double(a.z) + b.z + c.z) / 3;
                        check(!(x > cutout.x() + .0001 && x < cutout.x() + cutout.width() - .0001 &&
                                z > cutout.y() + .0001 && z < cutout.y() + cutout.height() - .0001),
                              "continuous surface never covers ready voxel/cave region");
                    } else if (!((a.x==b.x && b.x==c.x && (a.x==world.originX || a.x==world.originX+world.width)) ||
                                 (a.z==b.z && b.z==c.z && (a.z==world.originZ || a.z==world.originZ+world.depth))))
                        check(std::min({a.y, b.y, c.y}) >= 25,
                              "transition joins surface tops without world-depth skirts");
                }
                if (cutout == worldArea)
                    check(clipped->opaque.empty() && clipped->opaqueIndices.empty(),
                          "fully replaced surface has no unindexed fallback geometry");
            }
            const auto removed = cutout.intersected(worldArea);
            check(std::abs(visibleArea - (double(world.width) * world.depth -
                                          double(removed.width()) * removed.height())) < .05,
                  "clipped reference surface plus exact rectangle covers map without overlap or gaps");
        }
        std::atomic_bool cancelled{true};
        check(!wb::buildSurfaceMesh(world, tiles.front(), in, 3, .5, &cancelled),
              "cancelled build publishes no partial mesh");
        auto bad = wb::SurfaceGrid{3, std::vector<float>(16)};
        bool rejected = false;
        try {
            wb::triangulateSurface(bad, .5);
        } catch (const std::invalid_argument &) {
            rejected = true;
        }
        check(rejected, "reject non-power-of-two topology");
        // Top-face atlas colors, including high-frequency resource-pack patterns,
        // are sampled independently of terrain tessellation and vertex density.
        auto colored = wb::World::create({65, 7, -60, 24, 0, true, 65});
        auto assets = std::make_shared<wb::AssetLibrary>();
        assets->atlas = QImage(32, 32, QImage::Format_RGBA8888);
        for (int z = 0; z < 32; ++z)
            for (int x = 0; x < 32; ++x)
                assets->atlas.setPixelColor(x, z, x % 8 == 4 ? Qt::red : Qt::blue);
        colored.assets = assets;
        auto model = std::make_shared<wb::BlockModel>();
        wb::ModelFace face;
        face.normal = {0, 1, 0};
        face.uv[0] = {0, 0};
        face.uv[1] = {1, 0};
        face.uv[2] = {1, 1};
        face.uv[3] = {0, 1};
        model->faces.push_back(face);
        colored.models[wb::Grass] = model;
        const auto colors = wb::surfaceMaterials(colored);
        check(std::abs(colors.colors[wb::Grass].x() - .125f) < 1e-6 &&
                  std::abs(colors.colors[wb::Grass].z() - .875f) < 1e-6,
              "all texture samples contribute without scanning sparse edits");
        const auto tile = wb::planSurfaceTiles(colored).front();
        auto beforeColor = wb::buildSurfaceMesh(colored, tile, colors, 1);
        check(beforeColor->surfaceColors.size() == QSize(1, 1) && beforeColor->surfaceColorBytes() == 4,
              "uniform surface colors use one exact texel rather than a full-map RGBA allocation");
        const auto grassColor = beforeColor->surfaceColors.pixelColor(0, 0);
        colored.setBlock(2, 24, 4, wb::Stone);
        auto afterColor = wb::buildSurfaceMesh(colored, tile, colors, 2);
        check(beforeColor->opaqueIndices == afterColor->opaqueIndices &&
                  beforeColor->opaque.size() == afterColor->opaque.size(),
              "a material edit does not change geometry");
        check(afterColor->surfaceColors.pixelColor(35, 37) != grassColor &&
                  afterColor->surfaceColors.pixelColor(34, 37) == grassColor,
              "one-column material edits survive sparse adaptive geometry");
        for (const auto &v : afterColor->opaque) {
            if (!v.ny) {
                check(v.u<0 && v.v<0 && v.a==1, "sides do not repeat the upper texture or its emission");
                continue;
            }
            check(v.u >= 0 && v.u <= 1 && v.v >= 0 && v.v <= 1 && v.r == 1 && v.g == 1 && v.b == 1,
                  "surface page coordinates cover geometry without applying tint twice");
        }
        {
            auto imported = wb::World::create({32, 7, 30, 24, 0, true, 32});
            imported.heights.assign(std::vector<int16_t>(32 * 32, 24));
            const auto lava = imported.intern({"minecraft:lava", {{"level", "0"}}});
            const auto off = imported.intern({"minecraft:redstone_lamp", {{"lit", "false"}}});
            const auto on = imported.intern({"minecraft:redstone_lamp", {{"lit", "true"}}});
            check(!imported.models[off]->emission && imported.models[on]->emission == 1,
                  "light depends on the actual block state");
            auto map = std::make_shared<wb::ImportedMap>();
            map->runs = {{24, wb::Stone}, {29, uint16_t(lava)}};
            map->columns.resize(32 * 32, {0, 1, 24, 0});
            for (int z = -4; z <= 4; ++z)
                for (int x = -4; x <= 4; ++x)
                    map->columns[imported.column(x, z)] = {0, 2, 29, 0};
            imported.imported = map;
            auto page = wb::planSurfaceTiles(imported).front();
            const auto palette = wb::surfaceMaterials(imported);
            page.mesh = wb::buildSurfaceMesh(imported, page, palette, 1);
            const auto molten = page.mesh->surfaceColors.pixelColor(17, 17);
            check(molten.red() > molten.green() && molten.alpha() == 0 &&
                      page.mesh->surfaceColors.pixelColor(2, 2).alpha() == 255,
                  "far color page retains emission independently from terrain opacity");
            check(page.mesh->upper.y() == 29.875f && page.mesh->water.empty() && imported.height(0, 0) == 24,
                  "exposed lava rises above the bed without changing the sea or editable terrain");
            check(wb::recolorSurface(imported, page, palette, 2) == page.mesh,
                  "recolor agrees with original lava projection");
            const auto preview = wb::buildInteractiveSurfaceMesh(imported, page, palette, 3);
            check(preview->water.empty(), "provisional sea does not cover an imported lava pool");
            const auto exact = wb::buildChunkMesh(imported, 0, 0, 4);
            for (const auto &mesh : {preview, exact})
                check(std::any_of(mesh->opaque.begin(), mesh->opaque.end(),
                                  [](const auto &v) { return v.y == 29.875f && v.a == wb::Vertex::ExposedLava; }),
                      "preview and exact mesh retain the elevated emitting lava surface");
            auto topLight = [](const auto &mesh, int x, int z, int y) {
                float best = 0;
                // The same corner can belong to four different top faces.
                for (size_t i = 0; i + 5 < mesh->opaque.size(); i += 6) {
                    const auto &v = mesh->opaque[i], &q = mesh->opaque[i + 2];
                    if (v.ny > .9f && v.y == y && v.x + q.x == 2 * x + 1 && v.z + q.z == 2 * z + 1)
                        best = std::max(best, wb::Vertex::incident(v.a).length());
                }
                return best;
            };
            check(topLight(exact,5,0,25) > topLight(exact,9,0,25) && topLight(exact,9,0,25) > 0 &&
                  topLight(exact,9,0,25) > topLight(exact,15,15,25) && topLight(exact,15,15,25)>0,
                  "warmth decays radially out to the diagonal of the imported lava bank");
            const auto bank = page.mesh->surfaceColors.pixelColor(22,17);
            check(bank.alpha() < 255 && bank.alpha() > 51, "far bank receives light without becoming lava");
            auto blocks = wb::World::create({32, 7, -30, 24, 0, true, 32});
            auto source = blocks.intern({"minecraft:lava", {{"level", "0"}}});
            blocks.setBlock(-2,25,0,source);
            check(topLight(wb::buildChunkMesh(blocks,0,0,5),1,0,25) > 0,
                  "warmth crosses the local chunk boundary");
            check(topLight(wb::buildChunkMesh(blocks,0,0,5),12,0,25)>0,
                  "lava illuminates the bank fourteen cells away");
            const auto bankMesh=wb::buildChunkMesh(blocks,0,0,5);
            check(topLight(bankMesh,15,15,25)==0, "no energy outside the combined light radius");
            auto corners=[](const auto &mesh,int x,int z) {
                std::array<float,4> values{};
                for (size_t i=0;i+5<mesh->opaque.size();i+=6) {
                    const auto &v=mesh->opaque[i], &q=mesh->opaque[i+2];
                    if (v.ny<.9f || v.y!=25 || v.x+q.x!=2*x+1 || v.z+q.z!=2*z+1) continue;
                    for (int j=0;j<6;++j) {
                        const auto &p=mesh->opaque[i+j];
                        values[(p.x>x)*2+(p.z>z)]=p.a;
                    }
                }
                return values;
            };
            const auto east=corners(bankMesh,0,4);
            const auto west=corners(wb::buildChunkMesh(blocks,-1,0,5),-1,4);
            check(east[0]>wb::Vertex::Incident && east[0]!=east[1] &&
                  east[0]==west[2] && east[1]==west[3],
                  "lit quads vary within a face and match along the entire chunk seam");
            auto meanLight=[&](int x,int z) {
                float result=0;
                for (float a:corners(bankMesh,x,z)) result+=wb::Vertex::incident(a).length();
                return result*.25f;
            };
            check(meanLight(8,0)>.05f && std::abs(meanLight(8,0)-meanLight(4,8))<.015f,
                  "a single lava source has equal falloff for axial and oblique ten-cell paths");
            blocks.setBlock(-2,25,0,blocks.intern({"minecraft:redstone_lamp",{{"lit","false"}}}));
            check(topLight(wb::buildChunkMesh(blocks,0,0,5),1,0,25)==0,"unlit lamp releases light");
            blocks.setBlock(-2,25,0,blocks.intern({"minecraft:redstone_lamp",{{"lit","true"}}}));
            check(topLight(wb::buildChunkMesh(blocks,0,0,5),1,0,25)>0,"lit lamp crosses chunks");
            wb::StructureAsset fixture;
            fixture.width=8;
            fixture.depth=fixture.height=2;
            fixture.blocks.push_back({0,1,0,"minecraft:glowstone"});
            fixture.blocks.push_back({3,0,0,"minecraft:stone"});
            check(topLight(wb::buildAssetGhost(blocks,fixture),3,0,1)>0,
                  "structure lamp illuminates a separate stone surface");
            auto probeLight=[&](const QString &lamp) {
                wb::StructureAsset s;
                s.width=5; s.height=3; s.depth=3;
                s.blocks.push_back({0,1,1,lamp});
                s.blocks.push_back({2,1,1,"minecraft:stone"});
                const auto mesh=wb::buildAssetGhost(blocks,s);
                QVector3D front;
                int backs=0;
                for (const auto &v:mesh->opaque) {
                    if (v.x==2 && v.nx<-.9f) front=wb::Vertex::incident(v.a);
                    if (v.x==3 && v.nx>.9f) {
                        check(wb::Vertex::incident(v.a).isNull(),"light cannot wrap to reverse face");
                        ++backs;
                    }
                }
                check(backs==6 && !front.isNull(),"lamp reaches only the exposed side");
                return front;
            };
            const auto soul=probeLight("minecraft:soul_lantern");
            const auto fire=probeLight("minecraft:soul_fire");
            const auto sea=probeLight("minecraft:sea_lantern");
            const auto rod=probeLight("minecraft:end_rod");
            check(soul.z()>soul.x()*4 && fire.z()>fire.x()*4 && sea.z()>sea.x() &&
                  sea.x()>.5f*sea.z() && std::abs(rod.x()-rod.z())<.01f,"cold and white light sources");
            blocks.setBlock(-2,25,0,source);
            for (int z = -12; z <= 12; ++z)
                for (int y = 25; y < 38; ++y) blocks.setBlock(-1,y,z,wb::Stone);
            check(topLight(wb::buildChunkMesh(blocks,0,0,6),1,0,25) == 0,
                  "a solid wall occludes lava across chunks");
            // Block the straight segment with one voxel. Its top cannot see
            // the light. Adding a ceiling creates a real two-segment path.
            wb::StructureAsset corner;
            corner.width = 9;
            corner.depth = 5;
            corner.height = 6;
            corner.blocks.push_back({7, 0, 2, "minecraft:stone"});
            corner.blocks.push_back({1, 1, 2, "minecraft:sea_lantern"});
            const float direct = topLight(wb::buildAssetGhost(blocks, corner), 7, 2, 1);
            corner.blocks.push_back({4, 1, 2, "minecraft:stone"});
            const float occluded = topLight(wb::buildAssetGhost(blocks, corner), 7, 2, 1);
            for (int x = 0; x < 9; ++x)
                for (int z = 0; z < 5; ++z)
                    corner.blocks.push_back({x, 4, z, "minecraft:stone"});
            const float bounce = topLight(wb::buildAssetGhost(blocks, corner), 7, 2, 1);
            check(direct > bounce && bounce > .02f && occluded == 0,
                  "only a visible lit surface can bounce light over a blocker");
            for (int y = 0; y < 4; ++y)
                for (int z = 0; z < 5; ++z)
                    if (y != 1 || z != 2)
                        corner.blocks.push_back({4, y, z, "minecraft:stone"});
            check(topLight(wb::buildAssetGhost(blocks, corner), 7, 2, 1) == 0,
                  "a continuous partition blocks both paths");

            wb::StructureAsset seam;
            seam.width = seam.depth = 5;
            seam.height = 2;
            seam.blocks.push_back({0, 0, 0, "minecraft:stone"});
            seam.blocks.push_back({4, 1, 4, "minecraft:end_rod"});
            seam.blocks.push_back({2, 1, 1, "minecraft:stone"});
            seam.blocks.push_back({1, 1, 2, "minecraft:stone"});
            check(topLight(wb::buildAssetGhost(blocks, seam), 0, 0, 1) == 0,
                  "touching diagonal solids block a grazing ray");

            wb::StructureAsset hall;
            hall.width = hall.depth = 23;
            hall.height = 9;
            for (int x = 0; x < 23; ++x)
                for (int z = 0; z < 23; ++z)
                    hall.blocks.push_back({x, 0, z, "minecraft:stone"});
            hall.blocks.push_back({5, 8, 5, "minecraft:sea_lantern"});
            const float single = topLight(wb::buildAssetGhost(blocks, hall), 11, 11, 1);
            for (auto pos : {QPoint(17, 5), QPoint(5, 17), QPoint(17, 17)})
                hall.blocks.push_back({pos.x(), 8, pos.y(), "minecraft:sea_lantern"});
            const float four = topLight(wb::buildAssetGhost(blocks, hall), 11, 11, 1);
            check(single > 0 && four > single * 2 && four > .6f,
                  "separated hall lamps add at a distant floor");
            const auto order = hall.blocks;
            hall.blocks.clear();
            for (auto i = order.size(); i > 0; --i)
                hall.blocks.push_back(order[i - 1]);
            check(topLight(wb::buildAssetGhost(blocks, hall), 11, 11, 1) == four,
                  "light is independent of object source order");

            wb::StructureAsset stress;
            stress.width = stress.depth = 32;
            stress.height = 17;
            for (int x = 0; x < 32; ++x)
                for (int z = 0; z < 32; ++z)
                    for (int y = 0; y <= 16; y += 4)
                        stress.blocks.push_back(
                            {x, y, z, (x % 3 || z % 3) ? "minecraft:stone" : "minecraft:sea_lantern"});
            auto denseMesh = wb::buildAssetGhost(blocks, stress);
            check(topLight(denseMesh, 16, 16, 1) > .2f &&
                      std::all_of(
                          denseMesh->opaque.begin(), denseMesh->opaque.end(),
                          [](const auto &v) { return std::isfinite(v.a) && v.a >= 1 && v.a < 16777216; }),
                  "dense multi-storey lamps remain lit within the 24-bit face encoding");

            auto hallWorld = wb::World::create({64, 7, -30, 24, 0, true, 64});
            const auto lamp = hallWorld.intern({"minecraft:sea_lantern", {}});
            for (int x : {-6, 6})
                for (int z : {-6, 6})
                    hallWorld.setBlock(x, 32, z, lamp);
            const auto nearFloor = topLight(wb::buildChunkMesh(hallWorld, 0, 0, 1), 0, 0, 25);
            check(std::abs(four - nearFloor) < .02f,
                  "near chunks and the asset inspector agree across four chunks");
            {
                auto far = wb::World::create({64, 7, -30, 24, 0, true, 64});
                const auto emitter = far.intern({"minecraft:sea_lantern", {}});
                const auto in = wb::surfaceMaterials(far);
                auto patches = wb::planSurfaceTiles(far, 32);
                auto &west = patches[2], &east = patches[3];
                auto readPixel = [](const auto &tile, int x, int z) {
                    const auto &image = tile.mesh->surfaceColors;
                    if (image.width() == 1) return image.pixelColor(0, 0);
                    return image.pixelColor(x - tile.area.left() + 1, z - tile.area.top() + 1);
                };
                east.mesh = wb::buildSurfaceMesh(far, east, in, 1);
                const auto original = readPixel(east, 2, 8);
                far.setBlock(-3, 30, 8, emitter);
                west.mesh = wb::buildSurfaceMesh(far, west, in, 2);
                east.mesh = wb::recolorSurface(far, east, in, 2);
                const auto lit = readPixel(east, 2, 8);
                check(lit.alpha() > 51 && lit.alpha() < 255 && lit.blue() >= original.blue() &&
                          readPixel(east, 19, 8).alpha() == 255,
                      "distant terrain receives a raised hand-placed lamp across the patch boundary");
                for (int x : {-1, 0, 1})
                    check(readPixel(west, x, 8) == readPixel(east, x, 8),
                          "independently baked page borders agree");
                check(wb::refreshPlacementSurface(far, east, in, {far.column(2, 8)}, 3, true) == east.mesh,
                      "adjacent contact refresh preserves baked light");
                const auto coarse = wb::buildInteractiveSurfaceMesh(far, east, in, 3);
                check(std::any_of(coarse->opaque.begin(), coarse->opaque.end(), [](const auto &v) {
                          return v.x == .5f && v.z == 8.5f && wb::Vertex::incident(v.a).z() > 0;
                      }), "gesture mesh receives the same lamp");
                for (int y = 25; y < 35; ++y)
                    for (int z = -8; z <= 24; ++z)
                        far.setBlock(-1, y, z, wb::Stone);
                auto blocked = east;
                blocked.mesh = wb::recolorSurface(far, east, in, 4);
                check(readPixel(blocked, 2, 8) == original, "a solid partition blocks far light");
                auto scene = wb::World::create({64, 7, -30, 24, 0, true, 64});
                const auto mounted = scene.intern({"minecraft:sea_lantern", {}});
                auto gen = std::make_shared<wb::GeneratedCreation>(scene.width, scene.depth);
                gen->objects.push_back({"fixture", "fixture", {}});
                auto place = [&](int x, int y, int z, wb::Block b) {
                    const auto key = scene.key(x, y, z);
                    gen->cells[key] = b;
                    gen->objectCells[key] = 0;
                };
                place(-3, 30, 8, mounted);
                for (int x = -12; x < -4; ++x)
                    for (int z = 4; z < 12; ++z)
                        place(x, 25, z, wb::Stone);
                scene.generated = gen;
                const auto objects = wb::buildCreationMeshes(scene, 5);
                auto litGeometry = [](const auto &mesh) {
                    return std::any_of(mesh->opaque.begin(), mesh->opaque.end(), [](const auto &v) {
                        return wb::Vertex::incident(v.a).z() > 0;
                    });
                };
                check(objects.size() == 1 && !objects[0].lods.empty() && litGeometry(objects[0].mesh) &&
                          std::all_of(objects[0].lods.begin(), objects[0].lods.end(), litGeometry),
                      "structure LOD chain preserves incident light");
                for (const auto &lod:objects[0].lods) {
                    size_t emitter=0;
                    for (auto i:lod->opaqueIndices)
                        if (lod->opaque[i].a==2.f) ++emitter;
                    check(emitter==36,"all six faces of a distant freestanding lamp survive every LOD");
                }
                const auto sceneColors = wb::surfaceMaterials(scene);
                east.mesh = wb::buildSurfaceMesh(scene, east, sceneColors, 5);
                check(readPixel(east, 2, 8).alpha() < 255, "structure lamps illuminate distant terrain");
                scene.setBlock(-3, 30, 8, wb::Air);
                east.mesh = wb::recolorSurface(scene, east, sceneColors, 6);
                check(readPixel(east, 2, 8) == original && !east.mesh->surfaceLighting,
                      "an explicit override extinguishes the structure lamp on refresh");
            }
            auto cache = wb::makeSculptCache();
            wb::StructureAsset edit;
            edit.width = 19;
            edit.depth = 3;
            edit.height = 4;
            edit.blocks.push_back({17, 0, 1, "minecraft:stone"});
            auto sculpt = [&](const auto &changes) {
                float result = 0;
                for (const auto &m : wb::sculptMeshes(*cache, hallWorld, edit, changes, 384))
                    result = std::max(result, topLight(m, 17, 1, 1));
                return result;
            };
            std::map<std::tuple<int, int, int>, QString> changes;
            const auto dark = sculpt(changes);
            changes[{12, 1, 1}] = "minecraft:sea_lantern";
            const auto placed = sculpt(changes);
            changes.clear();
            check(dark == 0 && placed > .2f && sculpt(changes) == 0,
                  "placing and removing a sculpt light invalidates receivers across tiles");
            // A submerged light is still emissive, but must not disable the water fog.
            map->runs.push_back({30, wb::Water});
            map->columns[imported.column(0, 0)] = {0, 3, 30, 0};
            map->runs.push_back({24, uint16_t(on)});
            map->runs.push_back({30, wb::Water});
            map->columns[imported.column(1, 0)] = {3, 2, 30, 0};
            const auto underwater = wb::buildSurfaceMesh(imported, page, palette, 5);
            check(!underwater->water.empty() && underwater->surfaceColors.pixelColor(17, 17).alpha() != 0 &&
                      underwater->surfaceColors.pixelColor(18, 17).alpha() == 51,
                  "a submerged lamp and lava leave water rendering active");
        }
        // Exercise both voxel and asset paths. A two-cell column meets a
        // one-cell column exactly at the low surface, even at a chunk border.
        for (bool molten : {false, true}) {
            auto w = wb::World::create({64, 7, -30, 0, 0, true});
            const auto id = molten ? "minecraft:lava[level=0]" : "minecraft:water[level=0]";
            const wb::Block fluid = molten ? w.intern({"minecraft:lava", {{"level","0"}}}) : wb::Water;
            w.setBlock(15,1,0,fluid);
            w.setBlock(15,2,0,fluid);
            w.setBlock(16,1,0,fluid);
            w.setBlock(17,1,0,wb::Stone);
            const auto high = wb::buildChunkMesh(w,0,0,1);
            const auto low = wb::buildChunkMesh(w,1,0,1);
            auto inspect = [&](const wb::MeshPtr &part, float edge) {
                const auto &stream = molten ? part->opaque : part->water;
                float area = 0;
                for (size_t i=0; i+5<stream.size(); i+=6) {
                    const auto &a=stream[i], &b=stream[i+2];
                    if (a.x != edge || a.nx < .9f || a.z+b.z != 1 || std::max(a.y,b.y)<=1) continue;
                    check(std::min(a.y,b.y)>=1.875f && std::max(a.y,b.y)<=2.875f,
                          "waterfall edge matches both lowered levels");
                    area+=std::abs(a.y-b.y);
                }
                check(area==1.f, "no missing or doubled waterfall lip");
            };
            inspect(high,16);
            check(std::any_of(low->opaque.begin(),low->opaque.end(),[](const auto &v) {
                    return v.x==17 && v.nx<-.9f && v.y==2 && v.z<=1;
                }),"lowered liquid exposes solid bank");
            const auto picked=w.raycast({15.5f,9,.5f},{0,-1,0});
            check(picked.valid && picked.block==fluid && picked.y==2 && picked.position.y()==2.875f &&
                  w.block(15,2,0)==fluid && w.height(15,0)==0, "lowered top pick preserves cell and terrain");
            const auto skim=w.raycast({16.5f,1.94f,.5f},{1,0,0});
            check(skim.valid && skim.block==wb::Stone && skim.x==17,"horizontal pick in free liquid gap hits bank");
            wb::StructureAsset s;
            s.width=2; s.height=3; s.depth=1;
            s.blocks.push_back({0,1,0,id});
            s.blocks.push_back({0,2,0,id});
            s.blocks.push_back({1,1,0,id});
            const auto ghost=wb::buildAssetGhost(w,s);
            inspect(ghost,1);
            check(ghost->upper.y()==2.875f,"structure preview agrees with exact fluid heights");
        }
        // Independently count sea-level cell coverage across odd rectangular
        // patch boundaries and the exact-region cutout. No cell may be repeated.
        auto lake = wb::World::create({97, 42, 12, 0, 0, true, 65});
        const QRect exact(-16, -16, 32, 32);
        lake.setBlock(25, 12, 10, wb::Air);
        lake.setBlock(26, 12, 10, wb::Stone);
        lake.setBlock(27, 13, 10, wb::Stone);
        lake.heights.set(lake.column(28, 10), 24);
        std::map<std::pair<int, int>, int> waterCoverage;
        auto accumulate = [&](const wb::MeshPtr &mesh) {
            check(mesh->water.size() % 6 == 0, "water consists of complete quads");
            for (size_t i = 0; i < mesh->water.size(); i += 6) {
                const auto &a = mesh->water[i];
                if (a.ny < .9f || a.y != 12.875f) continue;
                float x0=a.x, x1=a.x, z0=a.z, z1=a.z;
                for(size_t k=i;k<i+6;++k) {
                    const auto &p=mesh->water[k];
                    x0=std::min(x0,p.x); x1=std::max(x1,p.x); z0=std::min(z0,p.z); z1=std::max(z1,p.z);
                }
                for(int z=int(z0);z<int(z1);++z)for(int x=int(x0);x<int(x1);++x)++waterCoverage[{x,z}];
            }
        };
        const auto waterColors=wb::surfaceMaterials(lake);
        for (const auto &tile : wb::planSurfaceTiles(lake,32))
            accumulate(wb::buildSurfaceMesh(lake,tile,waterColors,1,1,nullptr,exact));
        for(int z=-1;z<=0;++z)for(int x=-1;x<=0;++x)accumulate(wb::buildChunkMesh(lake,x,z,1));
        for(int z=lake.originZ;z<lake.originZ+lake.depth;++z)for(int x=lake.originX;x<lake.originX+lake.width;++x) {
            const auto above=lake.block(x,13,z);
            const bool wet=lake.block(x,12,z)==wb::Water && (above==wb::Air||lake.models[above]->translucent) && above!=wb::Water;
            check(waterCoverage[{x,z}]==int(wet),"exactly one water top per authoritative wet cell, including boundaries and air overrides");
        }
        auto ocean=wb::World::create({16384,42,12,0,0,true,8192});
        const auto oceanTile=wb::planSurfaceTiles(ocean,256).front();
        const auto oceanMesh=wb::buildSurfaceMesh(ocean,oceanTile,wb::surfaceMaterials(ocean),1);
        check(oceanMesh->water.size()==6,"flat open water patch merges to two triangles, not per-cell quads");
        {
            // SeamAtlas has an eight-block ocean. A flat 256x256 shallow patch
            // used to require 98,304 vertices before any coast was visible.
            auto shoal=wb::World::create({257,42,12,4,0,true,257});
            const auto patch=wb::planSurfaceTiles(shoal,256).front();
            const auto materials=wb::surfaceMaterials(shoal);
            const auto calm=wb::buildSurfaceMesh(shoal,patch,materials,1);
            check(calm->water.size()==6 && calm->water.front().a==8.f/64.f,
                  "one shallow quad includes the final odd world-edge row and column");
            const int x0=shoal.originX,z0=shoal.originZ;
            shoal.heights.set(shoal.column(x0+64,z0+64),9);
            shoal.setBlock(x0+129,12,z0+129,wb::Air);
            const QRect nearPatch(x0+80,z0+48,32,32), moving(x0+12,z0+132,19,17);
            const auto coast=wb::buildSurfaceMesh(shoal,patch,materials,2,1,nullptr,nearPatch,{moving});
            check(coast && coast->water.size()%6==0 && coast->water.size()<600,
                  "isolated shoal, holes and voxel handoff do not subdivide all open water");
            std::vector<int> covered(shoal.width*shoal.depth);
            int slopes=0;
            for (size_t i=0;i<coast->water.size();i+=6) {
                const auto *v=coast->water.data()+i;
                bool slope=false;
                for (int j=0;j<6;++j) {
                    const int x=std::min(int(v[j].x),x0+shoal.width-1),z=std::min(int(v[j].z),z0+shoal.depth-1);
                    check(v[j].y==12.875f && v[j].a==(12-shoal.height(x,z))/64.f,
                          "merged sea preserves free surface and depth tint samples");
                    slope |= v[j].a!=v[0].a;
                }
                if (slope) {
                    ++slopes;
                    check(v[1].x-v[0].x==2 && v[1].z-v[0].z==2,
                          "shallow depth gradients retain their original interpolation footprint");
                }
                for (int z=int(v[0].z);z<int(v[1].z);++z)
                    for (int x=int(v[0].x);x<int(v[1].x);++x)
                        ++covered.at(shoal.column(x,z));
            }
            check(slopes==4,"four shallow quads share the raised bed sample");
            for (int z=z0;z<z0+shoal.depth;++z)
                for (int x=x0;x<x0+shoal.width;++x)
                    check(covered.at(shoal.column(x,z))==int(!nearPatch.contains(x,z) && !moving.contains(x,z) &&
                                                              shoal.block(x,12,z)==wb::Water),
                          "merged water never bridges air, moving assets or exact chunks");
        }
        const auto seaPreview=wb::buildInteractiveSurfaceMesh(ocean,oceanTile,wb::surfaceMaterials(ocean),2);
        for (const auto &mesh : {oceanMesh,seaPreview})
            check(!mesh->water.empty() && std::all_of(mesh->water.begin(),mesh->water.end(),
                  [](const auto &v){return v.y==12.875f;}), "sea and navigation preview agree on free surface");
        wb::Environment original, loaded;
        auto previewWorld=wb::World::create({263,42,12,25,35,false,137});
        const auto previewHeights=previewWorld.heights;
        const auto previewColors=wb::surfaceMaterials(previewWorld);
        for(int stride:{8,16,32}) for(const auto &t:wb::planSurfaceTiles(previewWorld,128)) {
            const auto preview=wb::buildInteractiveSurfaceMesh(previewWorld,t,previewColors,2,nullptr,stride);
            check(preview && preview->provisional,"interactive mesh is explicitly temporary");
            double area=0;
            for(size_t i=0;i<preview->opaqueIndices.size();i+=3) {
                const auto &a=preview->opaque[preview->opaqueIndices[i]], &b=preview->opaque[preview->opaqueIndices[i+1]], &c=preview->opaque[preview->opaqueIndices[i+2]];
                area+=std::abs((b.x-a.x)*(c.z-a.z)-(c.x-a.x)*(b.z-a.z))*.5;
            }
            const double w0=t.area.width()+.5*(t.area.x()==previewWorld.originX)+.5*(t.area.x()+t.area.width()==previewWorld.originX+previewWorld.width-1);
            const double d0=t.area.height()+.5*(t.area.y()==previewWorld.originZ)+.5*(t.area.y()+t.area.height()==previewWorld.originZ+previewWorld.depth-1);
            check(std::abs(area-w0*d0)<.01,"sparse preview covers rectangular patches without gaps or overlap");
            for(const auto &v:preview->opaque) {
                check(std::isfinite(v.nx) && std::isfinite(v.ny) && std::isfinite(v.nz) && v.ny>=0,
                      "preview normals remain finite and point upward");
            }
            for(int edge=0;edge<4;++edge) {
                const bool vertical=edge<2;
                const int fixed=vertical?(edge==0?t.area.x():t.area.x()+t.area.width()):(edge==2?t.area.y():t.area.y()+t.area.height());
                if((vertical && (fixed==previewWorld.originX || fixed==previewWorld.originX+previewWorld.width-1)) ||
                   (!vertical && (fixed==previewWorld.originZ || fixed==previewWorld.originZ+previewWorld.depth-1))) continue;
                for(int j=0;j<=(vertical?t.area.height():t.area.width());++j) {
                    const int x=vertical?fixed:t.area.x()+j,z=vertical?t.area.y()+j:fixed;
                    const float px=x+.5f+(x==previewWorld.originX?-.5f:x==previewWorld.originX+previewWorld.width-1?.5f:0.f);
                    const float pz=z+.5f+(z==previewWorld.originZ?-.5f:z==previewWorld.originZ+previewWorld.depth-1?.5f:0.f);
                    check(std::any_of(preview->opaque.begin(),preview->opaque.end(),[&](const auto &v){return v.x==px&&v.z==pz&&v.y==previewWorld.height(x,z)+1;}),
                          "temporary border matches every full-resolution neighbour column");
                }
            }
            if(t.area.width()==128 && t.area.height()==128)
                check(preview->sampleCount<2000,"interactive work avoids dense per-column evaluation");
        }
        // Partial edge tiles, mixed detail, and a neighbour reverting to
        // full quality during the gesture must all keep the same seam.
        const auto previewTiles = wb::planSurfaceTiles(previewWorld,128);
        const std::vector<int> strides{32,32,8,32,32,0};
        const auto shared = wb::matchedPreviewEdges(strides,3);
        check(previewTiles.size()==strides.size(),"mixed preview fixture");
        auto edgeVertices=[](const wb::MeshPtr &mesh, bool vertical, float coordinate) {
            std::map<float,float> result;
            for(const auto &v:mesh->opaque)
                if (v.ny>0 && (vertical?v.x:v.z)==coordinate) result[vertical?v.z:v.x]=v.y;
            return result;
        };
        auto build=[&](int i, const auto &edges) {
            return wb::buildInteractiveSurfaceMesh(previewWorld,previewTiles[i],previewColors,3,nullptr,
                                                   strides[i],edges[i]);
        };
        auto a=build(0,shared), b=build(1,shared), c=build(2,shared), d=build(3,shared);
        const float seamX=previewTiles[1].area.x()+.5f, seamZ=previewTiles[3].area.y()+.5f;
        const auto east=edgeVertices(a,true,seamX), south=edgeVertices(a,false,seamZ);
        check(east.size()==5 && east==edgeVertices(b,true,seamX) &&
              south.size()==5 && south==edgeVertices(d,false,seamZ),
              "coarse preview edges have identical positions, heights and segmentation");
        const auto mixed=edgeVertices(b,true,seamX+128);
        check(mixed.size()==129 && mixed==edgeVertices(c,true,seamX+128),
              "different preview strides join at full resolution");
        auto restored=strides;
        restored[1]=0;
        const auto full=wb::matchedPreviewEdges(restored,3);
        const auto restoredMesh=build(0,full);
        check(edgeVertices(restoredMesh,true,seamX).size()==129 &&
              edgeVertices(restoredMesh,false,seamZ)==south && a->sampleCount<restoredMesh->sampleCount,
              "only the edge facing a restored exact neighbour becomes dense");
        check(previewWorld.heights==previewHeights,"interactive sampling leaves authoritative data unchanged");
        auto legacy=wb::saveEnvironment(original);
        for(const char *key:{"clouds","water","waterWaves","waterReflections","shadows","waveStrength","waveDensity","waveSpeed"})legacy.remove(key);
        QString envError;
        check(wb::loadEnvironment(legacy,loaded,envError)&&loaded.clouds&&loaded==original,"old v9 environment gets compatible cloud/water/shadow defaults");
        wb::Environment updated;
        check(wb::patchEnvironment(original,{{"water",false},{"waterWaves",false},{"waterReflections",false},{"shadows",false},{"waveStrength",80},{"waveDensity",72},{"waveSpeed",18}},updated,envError),"new effect controls validate");
        check(wb::loadEnvironment(wb::saveEnvironment(updated),loaded,envError)&&loaded==updated,"all effect controls serialize");
        check(!wb::patchEnvironment(original,{{"waveStrength",101}},updated,envError)&&!wb::patchEnvironment(original,{{"waveDensity",0}},updated,envError)&&!wb::patchEnvironment(original,{{"shadows",1}},updated,envError),"effect range and type errors rejected");
        std::cout << QJsonDocument(reports).toJson().constData() << "\nSurface checks: " << checks
                  << " passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL: " << e.what() << " after " << checks << " checks\n";
        return 1;
    }
}
