#include "DxrScene.h"
#include "core/Mesh.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>
#include <wrl/client.h>

namespace wb {
namespace {
using Microsoft::WRL::ComPtr;
using Inputs = D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS;
using Instance = D3D12_RAYTRACING_INSTANCE_DESC;
using Metadata = std::array<uint32_t, 4>;
using Matrix = std::array<float, 12>;
static_assert(sizeof(Vertex) == 48 && offsetof(Vertex, x) == 0);
static_assert(sizeof(Instance) == 64 && sizeof(Metadata) == 16);

constexpr uint64_t Page = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
constexpr size_t MaxInstances = 65536;
constexpr unsigned MaxBuilds = 32;
constexpr unsigned FrameTriangles = 131072;
constexpr uint64_t aligned(uint64_t bytes, uint64_t alignment = Page) {
    return (bytes + alignment - 1) & ~(alignment - 1);
}

struct Buffer {
    ComPtr<ID3D12Resource> resource;
    uint64_t bytes = 0;
    auto address() const { return resource->GetGPUVirtualAddress(); }

    // All committed allocations, including the CPU-visible table, are charged
    // at heap granularity. Replacements are released before allocating a batch.
    bool allocate(ID3D12Device *device, uint64_t size,
                  D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE) {
        if (resource)
            return size == bytes;
        const bool upload = state == D3D12_RESOURCE_STATE_GENERIC_READ;
        D3D12_HEAP_PROPERTIES props{};
        props.Type = upload ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_DEFAULT;
        props.CreationNodeMask = props.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = size;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (!upload)
            desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (device->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes > size ||
            FAILED(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                                   IID_PPV_ARGS(&resource))))
            return false;
        bytes = size;
        return true;
    }
};

struct Candidate {
    const DxrScene::Input *input;
    Matrix transform;
    float distance2;
};

// Test the distance to the transformed box. Checking just the center would
// discard tall terrain chunks, long walls, and objects spanning the camera.
void collect(std::vector<Candidate> &out, const DxrScene::Input &input, const QVector3D &camera,
             std::span<UINT> seen) {
    const auto &m = input.transform;
    const auto &mesh = *input.mesh;
    const auto half = (mesh.upper - mesh.lower) * .5f;
    const auto center = m.map(half.isNull() ? mesh.center : mesh.lower + half) - camera;
    QVector3D extent;
    Matrix matrix;
    // Normalize signed zero so equal poses always choose the same bucket.
    auto bits = [](float v) { return std::bit_cast<UINT>(v == 0 ? 0.f : v); };
    UINT linear = 0;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            matrix[i * 4 + j] = m(i, j);
            linear = linear * 16777619u ^ bits(m(i, j));
            extent[i] += std::abs(m(i, j) * half[j]);
        }
    }
    auto add = [&](const QVector3D &offset) {
        const auto relative = center + offset;
        float d2 = 0;
        for (int i = 0; i < 3; ++i) {
            const float gap = std::max(std::abs(relative[i]) - extent[i], 0.f);
            d2 += gap * gap;
            matrix[i * 4 + 3] = m(i, 3) + offset[i];
        }
        if (!(d2 <= DxrScene::Radius * DxrScene::Radius))
            return;
        if (!seen.empty()) {
            UINT h =
                linear ^ std::rotl(bits(matrix[3]), 7) ^ std::rotl(bits(matrix[7]), 13) ^ bits(matrix[11]);
            h = (h ^ (h >> 16)) * 0x7feb352du;
            h = (h ^ (h >> 15)) * 0x846ca68bu;
            h ^= h >> 16;
            auto slot = h & (seen.size() - 1);
            while (seen[slot]) {
                if (out[seen[slot] - 1].transform == matrix)
                    return;
                slot = (slot + 1) & (seen.size() - 1);
            }
            seen[slot] = UINT(out.size() + 1);
        }
        out.push_back({&input, matrix, d2});
    };
    if (input.offsets.empty())
        add({});
    for (const auto &p : input.offsets)
        add(m.mapVector({p[0], p[1], p[2]}));
}

// Cache cutout coverage per 32x32 tile. Incomplete scans conservatively use
// alpha-tested ray hits. A resource pack change only changes instance flags,
// never invalidating the acceleration structures of the underlying meshes.
struct Coverage {
    struct Scan {
        qint64 key = 0;
        size_t next = 0;
        bool cutout = false;
    };
    qint64 key = 0;
    int side = 0;
    unsigned vertices = 0, tiles = 0;
    std::vector<uint8_t> state;
    void begin(const QImage *atlas) {
        vertices = 131072;
        tiles = 64;
        const auto id = atlas && !atlas->isNull() ? atlas->cacheKey() : 0;
        if (id == key)
            return;
        key = id;
        side = key && atlas->format() == QImage::Format_RGBA8888 && atlas->width() == atlas->height() &&
                       atlas->width() <= 16384 && atlas->width() % 32 == 0
                   ? atlas->width()
                   : 0;
        state.assign((side / 32) * (side / 32), 0);
    }
    static bool hasTransparency(const QImage &atlas, int x, int y) {
        for (int row = 0; row < 32; ++row) {
            const auto *p = atlas.constScanLine(y + row) + x * 4 + 3;
            for (int col = 0; col < 32; ++col)
                if (p[col * 4] != 255)
                    return true;
        }
        return false;
    }
    bool test(Scan &scan, const ChunkMesh &mesh, const QImage *atlas) {
        if (!key)
            return false;
        if (!side)
            return true;
        if (scan.key != key)
            scan = {key};
        if (scan.cutout)
            return true;
        for (; scan.next < mesh.opaque.size(); ++scan.next) {
            if (!vertices)
                return true;
            --vertices;
            const auto &v = mesh.opaque[scan.next];
            if (v.a < .05f)
                return scan.cutout = true;
            if (v.u < 0)
                continue;
            if (!(v.u < 1 && v.v >= 0 && v.v < 1))
                return scan.cutout = true;
            const int x = int(v.u * side) / 32, y = int(v.v * side) / 32;
            auto &tile = state[y * (side / 32) + x];
            if (!tile) {
                if (!tiles)
                    return true;
                --tiles;
                tile = hasTransparency(*atlas, x * 32, y * 32) ? 2 : 1;
            }
            if (tile == 2)
                return scan.cutout = true;
        }
        return false;
    }
};

struct Geometry {
    // Retain a source until the next producer fence. A buffer may later
    // hold another topology, in which case it gets a new generation.
    uint64_t generation = 0;
    ComPtr<ID3D12Resource> source;
    Buffer bottom;
    // One BLAS per immutable mesh, including meshes with only a blended
    // stream. Keep their original vertex ranges in the raster buffer.
    std::array<D3D12_RAYTRACING_GEOMETRY_DESC, 2> shapes{};
    UINT shapeCount = 0, opaqueVertices = 0;
    uint64_t size = 0, scratch = 0;
    uint32_t primitives = 0, offset = 0, stride = 0, words = 0;
    Coverage::Scan scan;
    bool keep = false;

    Inputs inputs() const {
        Inputs desc{};
        desc.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        desc.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
        desc.NumDescs = shapeCount;
        desc.pGeometryDescs = shapes.data();
        return desc;
    }

    bool describe(ID3D12Device5 *device, ID3D12Resource *buffer, const ChunkMesh &mesh) {
        const auto vertices = mesh.opaque.size();
        const auto indices = mesh.opaqueIndices.size();
        const auto count = indices ? indices : vertices;
        // Dx12Interop keeps the raster-only water stream in a separate buffer.
        const uint64_t start = (vertices + mesh.transparent.size()) * sizeof(Vertex);
        const uint64_t bytes = aligned(start + mesh.gpuIndexBytes(), 4);
        const auto desc = buffer->GetDesc();
        if (count % 3 || count > UINT_MAX || mesh.transparent.size() % 3 || bytes > UINT_MAX ||
            desc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER || desc.Width < bytes ||
            (desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) ||
            std::ranges::any_of(mesh.opaqueIndices, [vertices](auto i) { return i >= vertices; }))
            return false;
        source = buffer;
        words = UINT(bytes / 4);
        primitives = UINT((count + mesh.transparent.size()) / 3);
        offset = UINT(start);
        opaqueVertices = UINT(vertices);
        const auto address = source->GetGPUVirtualAddress();
        auto append = [&](UINT startVertex, UINT vertexCount, D3D12_RAYTRACING_GEOMETRY_FLAGS flags)
            -> D3D12_RAYTRACING_GEOMETRY_TRIANGLES_DESC & {
            auto &shape = shapes[shapeCount++];
            shape.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
            shape.Flags = flags;
            auto &tri = shape.Triangles;
            tri.VertexBuffer = {address + startVertex * sizeof(Vertex), sizeof(Vertex)};
            tri.VertexCount = vertexCount;
            tri.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
            return tri;
        };
        if (opaqueVertices) {
            auto &tri = append(0, opaqueVertices, D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE);
            if (indices) {
                stride = ChunkMesh::shortIndices(vertices) ? 2 : 4;
                tri.IndexFormat = stride == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
                tri.IndexBuffer = address + offset;
                tri.IndexCount = UINT(indices);
            }
        }
        if (!mesh.transparent.empty())
            append(opaqueVertices, UINT(mesh.transparent.size()), D3D12_RAYTRACING_GEOMETRY_FLAG_NONE);
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
        const auto build = inputs();
        device->GetRaytracingAccelerationStructurePrebuildInfo(&build, &info);
        size = aligned(info.ResultDataMaxSizeInBytes);
        scratch =
            aligned(info.ScratchDataSizeInBytes, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT);
        return address && size;
    }
};
struct Group {
    size_t first, end;
    float distance2;
    Geometry *geometry = nullptr;
    bool fresh = false;
};

Inputs topLevel(UINT count, D3D12_GPU_VIRTUAL_ADDRESS address = 0) {
    Inputs inputs{};
    inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
    inputs.NumDescs = count;
    inputs.InstanceDescs = address;
    return inputs;
}
void uav(ID3D12GraphicsCommandList4 *list, ID3D12Resource *resource = nullptr) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    barrier.UAV.pResource = resource;
    list->ResourceBarrier(1, &barrier);
}
} // namespace

struct DxrScene::Impl {
    ComPtr<ID3D12Device5> device;
    uint64_t budget;
    Buffer top, scratch, upload;
    std::unordered_map<ID3D12Resource *, Geometry> cache;
    std::vector<const Input *> sources;
    std::vector<UINT> seen;
    std::vector<Candidate> candidates;
    std::vector<Group> groups;
    std::vector<Instance> instances, previous;
    std::vector<Metadata> metadata, previousMetadata;
    Coverage coverage;
    D3D12_CPU_DESCRIPTOR_HANDLE heap{};
    std::array<ID3D12Resource *, MaxMeshes> bound{};
    UINT used = 0;

    Impl(ID3D12Device *gpu, uint64_t limit) : budget(limit) {
        if (gpu)
            gpu->QueryInterface(IID_PPV_ARGS(&device));
    }

    Result clear(uint64_t skipped) {
        cache.clear();
        top = scratch = upload = {};
        previous.clear();
        previousMetadata.clear();
        coverage = {};
        heap = {};
        Result result;
        result.skipped = skipped;
        return result;
    }

    void gather(std::span<const Input> input, const QVector3D &camera, Result &result) {
        candidates.clear();
        groups.clear();
        sources.clear();
        for (const auto &it : input) {
            if (!it.mesh || (it.mesh->opaque.empty() && it.mesh->transparent.empty()))
                continue;
            const float det = it.transform.determinant();
            if (!it.buffer || it.colorIndex > 16384 || !it.transform.isAffine() || !std::isfinite(det) ||
                !det) {
                ++result.skipped;
                continue;
            }
            sources.push_back(&it);
        }
        // Sort only draw records. Main, shadow and reflection passes can have
        // thousands of overlapping instances of one mesh. Deduplicate those
        // poses in a reusable flat table, comparing all 12 floats on collision.
        std::sort(sources.begin(), sources.end(), [](const Input *a, const Input *b) {
            if (a->buffer != b->buffer)
                return std::less<>{}(a->buffer, b->buffer);
            if (a->colorIndex != b->colorIndex)
                return a->colorIndex < b->colorIndex;
            return a->offsets.size() > b->offsets.size();
        });
        for (size_t i = 0; i < sources.size();) {
            size_t end = i, count = 0;
            while (end < sources.size() && sources[end]->buffer == sources[i]->buffer)
                count += std::max(size_t(1), sources[end++]->offsets.size());
            seen.assign(count > 1 ? std::bit_ceil(count * 2) : 0, 0);
            const size_t first = candidates.size();
            for (; i < end; ++i)
                collect(candidates, *sources[i], camera, seen);
            if (first == candidates.size())
                continue;
            float d2 = candidates[first].distance2;
            for (size_t j = first + 1; j < candidates.size(); ++j)
                d2 = std::min(d2, candidates[j].distance2);
            groups.push_back({first, candidates.size(), d2});
        }
        std::sort(groups.begin(), groups.end(), [](const Group &a, const Group &b) {
            return a.distance2 == b.distance2 ? a.first < b.first : a.distance2 < b.distance2;
        });
        if (groups.size() > MaxMeshes) {
            result.skipped += groups.size() - MaxMeshes;
            groups.resize(MaxMeshes);
        }
    }

    bool prepare(Result &result) {
        // Use an upper bound for the TLAS so new meshes can be admitted
        // incrementally without reallocating the table for every small edit.
        UINT capacity = std::bit_ceil(UINT(std::min(candidates.size(), MaxInstances)));
        uint64_t topBytes, tableBytes, scratchBytes;
        for (;;) {
            const auto inputs = topLevel(capacity);
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
            device->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &info);
            topBytes = aligned(info.ResultDataMaxSizeInBytes);
            tableBytes = aligned(capacity * (sizeof(Instance) + sizeof(Metadata)));
            scratchBytes = std::max(Page, aligned(info.ScratchDataSizeInBytes));
            if (!topBytes)
                return false;
            if (topBytes + tableBytes + scratchBytes + Page <= budget)
                break;
            if (capacity == 1)
                return false;
            capacity /= 2;
        }
        // In a dense scatter patch, retain the nearest copies regardless of
        // input or draw order. Preserve pose order within each retained group.
        if (candidates.size() > capacity) {
            std::vector<float> distances;
            distances.reserve(candidates.size());
            for (const auto &g : groups)
                for (size_t i = g.first; i < g.end; ++i)
                    distances.push_back(candidates[i].distance2);
            if (distances.size() > capacity) {
                std::nth_element(distances.begin(), distances.begin() + capacity, distances.end());
                const float cutoff = distances[capacity];
                auto ties = capacity - std::count_if(distances.begin(), distances.end(),
                                                     [cutoff](float d) { return d < cutoff; });
                result.skipped += distances.size() - capacity;
                for (auto &g : groups) {
                    const auto last = std::remove_if(candidates.begin() + g.first, candidates.begin() + g.end,
                                                     [&](const Candidate &c) {
                                                         if (c.distance2 == cutoff && ties) {
                                                             --ties;
                                                             return false;
                                                         }
                                                         return c.distance2 >= cutoff;
                                                     });
                    g.end = last - candidates.begin();
                }
                std::erase_if(groups, [](const Group &g) { return g.first == g.end; });
            }
        }
        auto bytes = topBytes + tableBytes;
        for (auto &[key, geometry] : cache)
            geometry.keep = false;
        uint64_t builtTriangles = 0, batchScratch = 0;
        for (auto &group : groups) {
            const auto &input = *candidates[group.first].input;
            if (bytes + scratchBytes + Page > budget) {
                ++result.skipped;
                continue;
            }
            auto it = cache.find(input.buffer);
            if (it != cache.end() && it->second.generation != input.generation) {
                cache.erase(it);
                it = cache.end();
            }
            const bool fresh = it == cache.end();
            if (fresh) {
                const auto &mesh = *input.mesh;
                const auto solid = mesh.opaqueIndices.empty() ? mesh.opaque.size() : mesh.opaqueIndices.size();
                const auto triangles = (solid + mesh.transparent.size()) / 3;
                // A single oversized mesh must still be able to make progress.
                if (result.built >= MaxBuilds ||
                    (result.built && builtTriangles + triangles > FrameTriangles)) {
                    ++result.pending;
                    continue;
                }
                it = cache.try_emplace(input.buffer).first;
                it->second.generation = input.generation;
                if (!it->second.describe(device.Get(), input.buffer, mesh)) {
                    ++result.skipped;
                    continue;
                }
            }
            auto &geometry = it->second;
            const auto needed = std::max(scratchBytes, aligned(geometry.scratch));
            if (bytes + geometry.size + needed > budget) {
                ++result.skipped;
                continue;
            }
            scratchBytes = needed;
            bytes += geometry.size;
            geometry.keep = true;
            group.geometry = &geometry;
            group.fresh = fresh;
            if (fresh) {
                ++result.built;
                builtTriangles += geometry.primitives;
                batchScratch += geometry.scratch;
            } else {
                ++result.reused;
            }
            result.instances += group.end - group.first;
            result.triangles += (group.end - group.first) * geometry.primitives;
        }
        if (!result.instances)
            return false;
        std::erase_if(cache, [](const auto &p) { return !p.second.keep; });
        // Build multiple BLAS with independent scratch ranges when there is
        // room. Prefer retaining meshes to retaining the temporary batch space.
        const uint64_t extra = std::min<uint64_t>(16ull << 20, (budget - bytes) / Page * Page);
        scratchBytes =
            std::max(scratchBytes, std::min(extra, std::max(aligned(batchScratch), scratch.bytes)));
        if (top.bytes != topBytes) {
            top = {};
            previous.clear();
        }
        if (scratch.bytes != scratchBytes)
            scratch = {};
        if (upload.bytes != tableBytes) {
            upload = {};
            previousMetadata.clear();
        }
        if (!top.allocate(device.Get(), topBytes) ||
            !scratch.allocate(device.Get(), scratchBytes, D3D12_RESOURCE_STATE_COMMON) ||
            !upload.allocate(device.Get(), tableBytes, D3D12_RESOURCE_STATE_GENERIC_READ))
            return false;
        for (auto &group : groups)
            if (group.fresh && !group.geometry->bottom.allocate(device.Get(), group.geometry->size))
                return false;
        result.bytes = bytes + scratchBytes;
        result.tlas = top.address();
        result.metadata = upload.address() + result.instances * sizeof(Instance);
        return true;
    }

    void describe(std::size_t index, Geometry *geometry, UINT stride) {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = DXGI_FORMAT_R32_TYPELESS;
        srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Buffer.NumElements = geometry ? geometry->words : 1;
        srv.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
        bound[index] = geometry ? geometry->source.Get() : nullptr;
        device->CreateShaderResourceView(bound[index], &srv, {heap.ptr + index * stride});
    }

    bool populate(D3D12_CPU_DESCRIPTOR_HANDLE base, UINT stride, const QImage *atlas, bool &rebuild) {
        if (heap.ptr != base.ptr) {
            heap = base;
            for (UINT i = 0; i < MaxMeshes; ++i)
                describe(i, nullptr, stride);
            used = 0;
        }
        // Stable ordering prevents small camera movements, changed draw order,
        // or repacking of the cascades from triggering a TLAS rebuild.
        std::sort(groups.begin(), groups.end(), [](auto &a, auto &b) { return a.first < b.first; });
        coverage.begin(atlas);
        instances.clear();
        metadata.clear();
        UINT slot = 0;
        for (auto &group : groups) {
            if (!group.geometry)
                continue;
            auto &geo = *group.geometry;
            if (group.fresh || bound[slot] != geo.source.Get())
                describe(slot, &geo, stride);
            for (size_t i = group.first; i < group.end; ++i) {
                const auto &candidate = candidates[i];
                const auto color = candidate.input->colorIndex;
                Instance instance{};
                std::memcpy(instance.Transform, candidate.transform.data(), sizeof(instance.Transform));
                instance.InstanceID = UINT(metadata.size());
                // Lighting rays can skip fully transparent instances in hardware.
                instance.InstanceMask = geo.opaqueVertices ? 0xff : 0x02;
                instance.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
                if (!color && coverage.test(geo.scan, *candidate.input->mesh, atlas))
                    instance.Flags |= D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE;
                instance.AccelerationStructure = geo.bottom.address();
                instances.push_back(instance);
                metadata.push_back(
                    {slot | (color << 16), geo.offset, geo.stride, geo.opaqueVertices});
            }
            ++slot;
        }
        for (UINT i = slot; i < used; ++i)
            describe(i, nullptr, stride);
        used = slot;

        const auto bytes = instances.size() * sizeof(Instance);
        rebuild |=
            instances.size() != previous.size() || std::memcmp(instances.data(), previous.data(), bytes) != 0;
        if (!rebuild && metadata == previousMetadata)
            return true;
        D3D12_RANGE noReads{};
        void *mapped = nullptr;
        if (FAILED(upload.resource->Map(0, &noReads, &mapped)))
            return false;
        std::memcpy(mapped, instances.data(), bytes);
        std::memcpy(static_cast<uint8_t *>(mapped) + bytes, metadata.data(),
                    metadata.size() * sizeof(Metadata));
        upload.resource->Unmap(0, nullptr);
        previous.swap(instances);
        previousMetadata.swap(metadata);
        return true;
    }

    // No allocation, fallible work, or cache eviction after the first command:
    // D3D12 command lists do not hold references to recorded resources.
    void record(ID3D12GraphicsCommandList4 *list) const {
        uint64_t cursor = 0;
        for (const auto &group : groups) {
            if (!group.fresh)
                continue;
            const auto &geo = *group.geometry;
            if (cursor + geo.scratch > scratch.bytes) {
                uav(list, scratch.resource.Get());
                cursor = 0;
            }
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build{};
            build.Inputs = geo.inputs();
            build.DestAccelerationStructureData = geo.bottom.address();
            build.ScratchAccelerationStructureData = scratch.address() + cursor;
            list->BuildRaytracingAccelerationStructure(&build, 0, nullptr);
            cursor += geo.scratch;
        }
        // Make all new BLAS visible to the TLAS build, including scratch reuse.
        uav(list);
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build{};
        build.Inputs = topLevel(UINT(previous.size()), upload.address());
        build.DestAccelerationStructureData = top.address();
        build.ScratchAccelerationStructureData = scratch.address();
        list->BuildRaytracingAccelerationStructure(&build, 0, nullptr);
        uav(list, top.resource.Get());
    }
};

DxrScene::DxrScene(ID3D12Device *device, uint64_t budget) : d(std::make_unique<Impl>(device, budget)) {}
DxrScene::~DxrScene() = default;
void DxrScene::clear() { d->clear(0); }
DxrScene::Result DxrScene::build(ID3D12GraphicsCommandList *list, std::span<const Input> input,
                                 const QVector3D &camera, D3D12_CPU_DESCRIPTOR_HANDLE base, UINT stride,
                                 const QImage *atlas) {
    ComPtr<ID3D12GraphicsCommandList4> commands;
    if (!d->device || !list || !base.ptr || !stride || FAILED(list->QueryInterface(IID_PPV_ARGS(&commands))))
        return d->clear(input.size());
    try {
        Result result;
        d->gather(input, camera, result);
        if (d->groups.empty())
            return d->clear(result.skipped);
        if (!d->prepare(result))
            return d->clear(d->groups.size());
        // A released BLAS address can be reused by the driver even when the
        // instance table compares equal. Always rebuild after a replacement.
        bool rebuild = result.built != 0;
        if (!d->populate(base, stride, atlas, rebuild))
            return d->clear(d->groups.size());
        if (rebuild)
            d->record(commands.Get());
        return result;
    } catch (const std::bad_alloc &) {
        return d->clear(input.size());
    }
}
} // namespace wb
