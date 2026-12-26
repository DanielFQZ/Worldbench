#include "Dx12Interop.h"
#include "core/MemoryBudget.h"
#include "DxrScene.h"
#ifdef WB_DXR
#include "WorldbenchDxr.h"
#endif
#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QLibrary>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <d3d11_4.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <future>
#include <map>
#include <mutex>
#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>
#include <rhi/qshader.h>
#include <set>
#include <string>
#include <wrl/client.h>

namespace wb {
namespace {
using Microsoft::WRL::ComPtr;
constexpr UINT MiB = 1024 * 1024;
constexpr DXGI_FORMAT Format = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr UINT MaxNewResources = 64, MaxMipLevels = 15;
constexpr UINT LightPage = 8, SurfacePage = 9, Tint = 10, FirstSurface = 11, FirstMipView = FirstSurface + Dx12Interop::MaxMeshes;
constexpr UINT FirstRaw = FirstMipView + (MaxNewResources + 5) * MaxMipLevels * 2;
constexpr UINT MaxViews = FirstRaw + DxrScene::MaxMeshes;
static_assert(sizeof(Vertex) == 48 && offsetof(Vertex, r) == 24 && offsetof(Vertex, u) == 40);
constexpr UINT MaxDynamicBytes = 44 * MiB;
constexpr UINT White = 0, Atlas = 1, Sea = 2, Sky = 3, Near = 4, Far = 5, Reflection = 6, SceneColor = 7;
constexpr UINT Frame = 0, CloseCascade = 1, DistantCascade = 2, Mirror = 3, Linear = 4;
constexpr UINT Irradiance = 5, Receiver = 6, TargetCount = 7;
constexpr UINT alignUp(UINT n, UINT alignment) {
    return (n + alignment - 1) & ~(alignment - 1);
}
using Scene = std::array<float, SceneFloats>; // shaders/voxel.vert Scene block (std140)
using Offset = std::array<float, 3>;
enum Pass { Opaque, Transparent, WaterPass, SkyDome, Shadow, Post, BoundsLines, BoundsFill, PassCount };

// Pixel shaders are the same QSB programs as QRhi. Downsample on the GPU
// after each complete upload, including odd dimensions and alpha/emission.
constexpr char MipHlsl[] = R"(
Texture2D<float4> source : register(t0);
SamplerState linearSampler : register(s0);
RWTexture2D<float4> dest : register(u0);
[numthreads(8,8,1)]
void main(uint3 p : SV_DispatchThreadID) {
    uint w,h;
    dest.GetDimensions(w,h);
    if (p.x<w && p.y<h)
        dest[p.xy]=source.SampleLevel(linearSampler,(p.xy+.5)/float2(w,h),0);
}
)";

struct Failure {
    HRESULT hr;
    const char *op;
};
void verify(HRESULT hr, const char *op) {
    if (FAILED(hr))
        throw Failure{hr, op};
}
struct SharedHandle {
    HANDLE value = nullptr;
    ~SharedHandle() {
        if (value)
            CloseHandle(value);
    }
};

D3D12_RESOURCE_BARRIER transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES from,
                                  D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER result{};
    result.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    result.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    return result;
}

ComPtr<ID3DBlob> compile(const char *src, size_t bytes, const char *name, const char *entry,
                         const char *profile) {
    ComPtr<ID3DBlob> code, error;
    const HRESULT result = D3DCompile(src, bytes, name, nullptr, nullptr, entry, profile,
                                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error);
    if (FAILED(result) && error)
        qWarning() << "DX12 shader" << name << static_cast<const char *>(error->GetBufferPointer());
    verify(result, "compile shader");
    return code;
}

ComPtr<ID3DBlob> shader(const char *name, std::initializer_list<int> bindings = {}) {
    // Packaged QSBs never change within a running process. Cache portable
    // bytecode only; pipeline states and native handles stay per device.
    static std::mutex guard;
    static std::map<std::string, ComPtr<ID3DBlob>, std::less<>> cache;
    std::scoped_lock lock(guard);
    if (auto it = cache.find(name); it != cache.end())
        return it->second;
    QFile file(QStringLiteral(":/shaders/") + QLatin1String(name) + QStringLiteral(".qsb"));
    if (!file.open(QIODevice::ReadOnly))
        throw Failure{E_FAIL, "missing QSB"};
    const auto qsb = QShader::fromSerialized(file.readAll());
    const QShaderKey key(QShader::HlslShader, 50);
    const auto source = qsb.shader(key);
    if (source.shader().isEmpty())
        throw Failure{E_FAIL, "missing QSB HLSL"};
    // The generated register order is not the order of GLSL bindings.
    // Reject a changed ABI instead of silently sampling the wrong resource.
    const auto native = qsb.nativeResourceBindingMap(key);
    int slot = 0;
    for (int binding : bindings) {
        const auto it = native.find(binding);
        if (it == native.end() || it->first != slot || it->second != slot)
            throw Failure{E_FAIL, "QSB texture register map"};
        ++slot;
    }
    const auto bytes = source.shader();
    auto binary = compile(bytes.constData(), bytes.size(), name, source.entryPoint().constData(),
                          qsb.stage() == QShader::VertexStage ? "vs_5_0" : "ps_5_0");
    cache.emplace(name, binary);
    return binary;
}

D3D12_RESOURCE_DESC imageDesc(UINT w, UINT h, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags,
                              UINT levels = 1) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = UINT16(levels);
    desc.DepthOrArraySize = desc.SampleDesc.Count = 1;
    desc.Format = format;
    desc.Flags = flags;
    return desc;
}
D3D12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE type = D3D12_HEAP_TYPE_DEFAULT) {
    D3D12_HEAP_PROPERTIES result{};
    result.Type = type;
    result.CreationNodeMask = result.VisibleNodeMask = 1;
    return result;
}
D3D12_RESOURCE_DESC bufferDesc(UINT bytes) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = bytes;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return desc;
}
QMatrix4x4 clipFromTexture(const float *texture) {
    // Invert ViewportRenderer::textureMatrix's D3D11 bias (Y down, depth 0..1).
    QMatrix4x4 m = QMatrix4x4(texture).transposed();
    m.setRow(0, 2 * m.row(0) - m.row(3));
    m.setRow(1, m.row(3) - 2 * m.row(1));
    return m;
}
} // namespace

struct Dx12Interop::Impl {
    QRhi *rhi;
    struct Engine {
        QLibrary library{QCoreApplication::applicationDirPath() + "/WorldbenchWicked.dll"};
        using Open = void *(*)(unsigned, unsigned, ID3D12CommandQueue **, ID3D12Resource **, HANDLE *, int *);
        using Resize = int (*)(void *, unsigned, unsigned, ID3D12Resource **, HANDLE *);
        Resize resize = nullptr;
        using Render = int (*)(void *, ID3D12CommandList *, const float *, int, int);
        using SceneTarget = ID3D12Resource *(*)(void *);
        Render render = nullptr;
        SceneTarget sceneTarget = nullptr;
        using Close = void (*)(void *);
        Close close = nullptr;
        void *surface = nullptr;
        HANDLE shared = nullptr;
        ~Engine() {
            if (surface)
                close(surface);
        }
    };
    std::unique_ptr<Engine> engine;
    ComPtr<ID3D11Device5> consumer;
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D11Texture2D> imported;
    ComPtr<ID3D11Fence> readFence;
    std::unique_ptr<QRhiTexture> texture;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> commands;
    ComPtr<ID3D12Resource> target, upload;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12DescriptorHeap> rtv, dsv, views;
    ComPtr<ID3D12RootSignature> root, computeRoot, postRoot;
    ComPtr<ID3D12PipelineState> pipelines[PassCount], linearPipelines[PassCount], mipPipeline;
    UINT viewStride = 0, rtvStride = 0, dsvStride = 0;
    UINT streamLimit = UINT(FrameBytes);
    UINT cursor = 0, dynamicCursor = 0, mipCursor = FirstMipView, creations = 0;
    uint8_t *mapped = nullptr;
    UINT width, height;
    // Odd values complete the producer draw, even ones the consumer copy.
    uint64_t submitted = 0, renderingToken = 0, copiedToken = 0;
    bool renderedAll = false, copiedAll = false, hasOutput = false;
    Stats stats;
    const bool useWicked, wantRays, sameFrame;
    bool antialias = false, renderedRays = false, canTrace = false;
    std::array<uint64_t, 3> versions{}, cached{};
    std::unique_ptr<DxrScene> rayScene;
    DxrScene::Result rayFrame;
    std::vector<DxrScene::Input> rayInputs;
    ComPtr<ID3D12RootSignature> rayRoot;
    ComPtr<ID3D12PipelineState> rayPipelines[2][3];
    ComPtr<IDXGIAdapter3> budgetAdapter;
    QElapsedTimer budgetClock;
    uint64_t dedicatedBytes = 0, geometryBudget = 0, textureBudget = 0;
    void refreshBudget() {
        if (budgetClock.isValid() && budgetClock.elapsed() < 500)
            return;
        budgetClock.start();
        DXGI_QUERY_VIDEO_MEMORY_INFO local{};
        if (!budgetAdapter || FAILED(budgetAdapter->QueryVideoMemoryInfo(
                                  0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local)))
            local = {};
        stats.localBudget = local.Budget;
        stats.localUsage = local.CurrentUsage;
        const auto held = stats.residentBytes + spareBytes;
        const auto limit = interopBudget(dedicatedBytes, local.Budget, local.CurrentUsage, held, stats.textureBytes);
        geometryBudget = limit.geometry;
        // Regression hook may restrict new allocations, never raise a device limit.
        const int testGeometryMiB = qEnvironmentVariableIntValue("WB_TEST_DX12_GEOMETRY_MIB");
        if (testGeometryMiB > 0)
            geometryBudget = (std::max)(held, (std::min)(geometryBudget, uint64_t(testGeometryMiB) * MiB));
        stats.geometryBudget = geometryBudget;
        // The mandatory 1x1 fallback occupies one allocation. Under pressure
        // it must not turn a recoverable budget limit into a device failure.
        stats.textureBudget = textureBudget = (std::max)(uint64_t(65536), limit.textures);
    }
    struct Texture {
        ComPtr<ID3D12Resource> gpu;
        uint64_t allocated = 0;
        qint64 key = 0;
        UINT slot = 0, rows = 0;
        bool ready = false;
    };
    struct Buffer {
        ComPtr<ID3D12Resource> gpu;
        UINT allocated = 0, uploaded = 0;
        uint64_t usedFrame = 0, generation = 0;
        UINT total = 0;
        bool optical = false;
    };
    struct Range {
        std::weak_ptr<const void> identity;
        uint64_t usedFrame = 0;
        // A reflection, shadow or ray draw never consumes water. Keep the
        // indexed surface and its BLAS stable as the main frustum changes.
        Buffer solid, water;
    };
    struct Target {
        ComPtr<ID3D12Resource> color, depth;
        UINT w = 0, h = 0, levels = 1;
    };
    struct Item {
        const ChunkMesh *mesh;
        Range *range;
        UINT colorSlot = White;
        Draw draw;
        UINT first = 0, count = 1, uniform = 0;
        float distance = 0;
        bool hasWater() const { return draw.water && !mesh->water.empty(); }
    };
    Target targets[TargetCount];
    bool useIrradiance = false;
    ComPtr<ID3D12PipelineState> irradiancePipeline;
    Texture white, atlas, mask, sky, tint;
    QImage fallback{1, 1, QImage::Format_RGBA8888};
    std::weak_ptr<const SeaExclusion> maskKey;
    std::map<const void *, Range> resident;
    // Buffers decay to COMMON after the previous submission. Recycle only
    // after ready(), always re-upload the streams and invalidate the old BLAS.
    std::multimap<UINT,ComPtr<ID3D12Resource>> spare;
    uint64_t generation = 0, spareBytes = 0;
    void trimSpare(uint64_t maximum) {
        while (spareBytes > maximum && !spare.empty()) {
            auto it=std::prev(spare.end());
            spareBytes-=it->first;
            spare.erase(it);
        }
    }
    std::map<qint64, Texture> pages;
    std::vector<UINT> freeViews;
    std::vector<Item> items;
    std::vector<const Item *> blended, reflectedAlpha;
    ComPtr<ID3D12InfoQueue> debug;
    std::future<void> compiling;
    explicit Impl(QRhi *rhi, QSize size, bool wicked, bool dxr, bool immediate)
        : rhi(rhi), width(size.width()), height(size.height()), useWicked(wicked),
          wantRays(dxr), sameFrame(immediate) {
        fallback.fill(Qt::white);
        for (UINT i = FirstMipView; i > FirstSurface; --i)
            freeViews.push_back(i - 1);
    }
    ~Impl() {
        if (compiling.valid())
            compiling.wait();
        // An in-flight D3D12 command list does not retain its resources.
        // Wait during teardown only. Device removal also completes the event.
        if (submitted && fence && fence->GetCompletedValue() < submitted)
            fence->SetEventOnCompletion(submitted, nullptr);
        if (mapped)
            upload->Unmap(0, nullptr);
        qInfo() << "DX12 interop frames/copies/uploaded/reused/bytes/busy/skipped" << stats.frames
                << stats.copies << stats.uploads << stats.reuses << stats.uploadBytes << stats.busy
                << stats.dropped;
    }
    void initialize() {
        if (!width || !height || width > 4096 || height > 4096 || uint64_t(width) * height > 9 * MiB)
            throw Failure{E_INVALIDARG, "target size"};
        const auto *native = static_cast<const QRhiD3D11NativeHandles *>(rhi->nativeHandles());
        auto *qtDevice = static_cast<ID3D11Device *>(native->dev);
        if (!qtDevice)
            throw Failure{E_NOINTERFACE, "Qt device"};
        verify(qtDevice->QueryInterface(IID_PPV_ARGS(&consumer)), "D3D11.4");
        ComPtr<ID3D11DeviceContext> qtContext;
        qtDevice->GetImmediateContext(&qtContext);
        verify(qtContext.As(&context), "D3D11 context");
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        verify(consumer.As(&dxgi), "DXGI");
        verify(dxgi->GetAdapter(&adapter), "Qt adapter");
        DXGI_ADAPTER_DESC info{};
        verify(adapter->GetDesc(&info), "adapter description");
        dedicatedBytes = info.DedicatedVideoMemory;
        adapter.As(&budgetAdapter);
        if (useWicked) {
            // Avoid entering Wicked's unsupported-device fatal error path.
            if (!IsProcessorFeaturePresent(PF_AVX_INSTRUCTIONS_AVAILABLE))
                throw Failure{E_NOINTERFACE, "Wicked AVX support"};
            ComPtr<ID3D12Device> probeDevice;
            verify(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&probeDevice)),
                   "Wicked D3D12 preflight");
            D3D12_FEATURE_DATA_SHADER_MODEL shaderModel{D3D_SHADER_MODEL_6_0};
            D3D12_FEATURE_DATA_ROOT_SIGNATURE rootVersion{D3D_ROOT_SIGNATURE_VERSION_1_1};
            if (FAILED(probeDevice->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaderModel, sizeof(shaderModel))) ||
                FAILED(probeDevice->CheckFeatureSupport(D3D12_FEATURE_ROOT_SIGNATURE, &rootVersion, sizeof(rootVersion))) ||
                shaderModel.HighestShaderModel < D3D_SHADER_MODEL_6_0 ||
                rootVersion.HighestVersion < D3D_ROOT_SIGNATURE_VERSION_1_1)
                throw Failure{E_NOINTERFACE, "Wicked shader or root signature support"};
            probeDevice.Reset();
            engine = std::make_unique<Engine>();
            engine->library.setLoadHints(QLibrary::PreventUnloadHint);
            auto open = reinterpret_cast<Engine::Open>(engine->library.resolve("wbWickedOpen"));
            engine->close = reinterpret_cast<Engine::Close>(engine->library.resolve("wbWickedClose"));
            engine->resize = reinterpret_cast<Engine::Resize>(engine->library.resolve("wbWickedResize"));
            engine->render = reinterpret_cast<Engine::Render>(engine->library.resolve("wbWickedRender"));
            engine->sceneTarget = reinterpret_cast<Engine::SceneTarget>(engine->library.resolve("wbWickedScene"));
            if (!open || !engine->close || !engine->resize || !engine->render || !engine->sceneTarget)
                throw Failure{E_NOINTERFACE, "Wicked surface library"};
            int rt = 0;
            ID3D12CommandQueue *q = nullptr;
            ID3D12Resource *color = nullptr;
            engine->surface = open(width, height, &q, &color, &engine->shared, &rt);
            if (!engine->surface || !q || !color || !engine->shared)
                throw Failure{E_FAIL, "Wicked target"};
            queue = q;
            target = color;
            verify(queue->GetDevice(IID_PPV_ARGS(&device)), "Wicked D3D12 device");
            stats.wicked = true;
            stats.raytracing = rt != 0;
        } else {
            verify(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)),
                   "D3D12 device");
        }

        const auto luid = device->GetAdapterLuid();
        if (luid.LowPart != info.AdapterLuid.LowPart || luid.HighPart != info.AdapterLuid.HighPart)
            throw Failure{E_FAIL, "adapter mismatch"};
        D3D12_COMMAND_QUEUE_DESC desc{};
        if (!queue)
            verify(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "graphics queue");
        verify(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)),
               "allocator");
        verify(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                         IID_PPV_ARGS(&commands)),
               "list");
        verify(commands->Close(), "close list");
        verify(device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence)), "producer fence");
        SharedHandle sync;
        verify(device->CreateSharedHandle(fence.Get(), nullptr, GENERIC_ALL, nullptr, &sync.value),
               "share fence");
        verify(consumer->OpenSharedFence(sync.value, IID_PPV_ARGS(&readFence)), "consumer fence");
        if (qEnvironmentVariableIntValue("WB_DX12_VALIDATION"))
            verify(device.As(&debug), "validation layer");
        createResources();
        refreshBudget();
        // File loading and D3D12 pipeline creation can take hundreds of
        // milliseconds on a cold cache. Keep QRhi and scene data exclusively
        // on the render thread. The worker touches the D3D12 device only.
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
        device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options));
        stats.raytracing = options.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1;
#ifdef WB_DXR
        D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_5};
        D3D12_FEATURE_DATA_D3D12_OPTIONS caps{};
        if (wantRays && stats.raytracing &&
            SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof model)) &&
            model.HighestShaderModel >= D3D_SHADER_MODEL_6_5 &&
            SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &caps, sizeof caps)) &&
            caps.ResourceBindingTier >= D3D12_RESOURCE_BINDING_TIER_2) {
            // BLAS capacity is independent of transient headroom at startup.
            const uint64_t budget = (std::min)(768ull * MiB, dedicatedBytes ? dedicatedBytes / 16 : 768ull * MiB);
            rayScene = std::make_unique<DxrScene>(device.Get(), budget);
        }
#endif
        compiling = std::async(std::launch::async, [this] { createPipeline(); });
        qInfo() << "DX12 shared target" << QString::fromWCharArray(info.Description) << "DXR tier"
                << int(options.RaytracingTier);
    }
    D3D12_CPU_DESCRIPTOR_HANDLE cpu(UINT index) const {
        auto view = views->GetCPUDescriptorHandleForHeapStart();
        view.ptr += SIZE_T(index) * viewStride;
        return view;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE gpu(UINT index) const {
        auto view = views->GetGPUDescriptorHandleForHeapStart();
        view.ptr += UINT64(index) * viewStride;
        return view;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE colorView(UINT id) const {
        auto view = rtv->GetCPUDescriptorHandleForHeapStart();
        view.ptr += SIZE_T(id) * rtvStride;
        return view;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE depthView(UINT id) const {
        auto view = dsv->GetCPUDescriptorHandleForHeapStart();
        view.ptr += SIZE_T(id) * dsvStride;
        return view;
    }
    void createTarget(UINT id, UINT w, UINT h) {
        auto &t = targets[id];
        if (w == t.w && h == t.h)
            return;
        t = {};
        t.w = w;
        t.h = h;
        const auto props = heap();
        if (id == Frame)
            t.color = target;
        else if (engine && id == Linear) {
            t.color = engine->sceneTarget(engine->surface);
            if (!t.color) throw Failure{E_FAIL, "Wicked scene target"};
        } else {
            const bool mirror = id == Mirror;
            t.levels = mirror ? std::bit_width((std::max)(w, h)) : 1;
            D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            if (mirror)
                flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            const auto fmt = id >= Linear ? DXGI_FORMAT_R16G16B16A16_FLOAT
                             : mirror     ? Format
                                          : DXGI_FORMAT_R32_FLOAT;
            const auto desc = imageDesc(w, h, fmt, flags, t.levels);
            D3D12_CLEAR_VALUE clear{desc.Format, {1.f, 0.f, 0.f, 1.f}};
            if (mirror)
                clear = {fmt, {32.f / 255, 44.f / 255, 59.f / 255, 1.f}};
            if (id >= Irradiance)
                clear = {fmt, {0.f, 0.f, 0.f, 0.f}};
            if (id == Linear)
                clear = {fmt, {32.f / 255, 44.f / 255, 59.f / 255, 0.f}};
            verify(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc,
                                                   D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &clear,
                                                   IID_PPV_ARGS(&t.color)),
                   "effect target");
            device->CreateShaderResourceView(t.color.Get(), nullptr,
                                             cpu(id == Receiver       ? SurfacePage
                                                 : id == Irradiance    ? LightPage
                                                 : id == Linear        ? SceneColor
                                                 : id == Mirror       ? Reflection
                                                 : id == CloseCascade ? Near
                                                                      : Far));
        }
        device->CreateRenderTargetView(t.color.Get(), nullptr, colorView(id));
        if (id == Receiver) return;
        auto image = imageDesc(w, h, DXGI_FORMAT_D32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        D3D12_CLEAR_VALUE clear{};
        clear.Format = image.Format;
        clear.DepthStencil.Depth = 1.f;
        verify(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &image,
                                               D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear,
                                               IID_PPV_ARGS(&t.depth)),
               "depth");
        device->CreateDepthStencilView(t.depth.Get(), nullptr, depthView(id));
    }
    void createOutput() {
        SharedHandle handle;
        if (!engine) {
            const auto props = heap();
            const auto image = imageDesc(width, height, Format, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
            const D3D12_CLEAR_VALUE clear{Format, {32.f / 255, 44.f / 255, 59.f / 255, 1.f}};
            verify(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_SHARED, &image,
                                                   D3D12_RESOURCE_STATE_COMMON, &clear,
                                                   IID_PPV_ARGS(&target)),
                   "shared color");
            verify(device->CreateSharedHandle(target.Get(), nullptr, GENERIC_ALL, nullptr, &handle.value),
                   "color handle");
        }
        verify(consumer->OpenSharedResource1(engine ? engine->shared : handle.value, IID_PPV_ARGS(&imported)),
               "import color");
        texture.reset(rhi->newTexture(QRhiTexture::RGBA8, {int(width), int(height)}, 1,
                                      QRhiTexture::UsedAsTransferSource));
        if (!texture->create() || !texture->nativeTexture().object)
            throw Failure{E_FAIL, "QRhi color"};
    }
    void createResources() {
        createOutput();
        auto descriptors = [&](D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count,
                               ComPtr<ID3D12DescriptorHeap> &out) {
            D3D12_DESCRIPTOR_HEAP_DESC desc{};
            desc.Type = type;
            desc.NumDescriptors = count;
            if (type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV)
                desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            verify(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&out)), "descriptor heap");
            return device->GetDescriptorHandleIncrementSize(type);
        };
        rtvStride = descriptors(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, TargetCount, rtv);
        dsvStride = descriptors(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, TargetCount, dsv);
        viewStride = descriptors(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, MaxViews, views);
        createTarget(Frame, width, height);
        const auto props = heap(D3D12_HEAP_TYPE_UPLOAD);
        const auto buffer = bufferDesc(FrameBytes + MaxDynamicBytes);
        verify(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &buffer,
                                               D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                               IID_PPV_ARGS(&upload)),
               "upload");
        D3D12_RANGE none{};
        verify(upload->Map(0, &none, reinterpret_cast<void **>(&mapped)), "map staging");
    }
    void signature(bool compute, ComPtr<ID3D12RootSignature> &result, bool post = false, bool ray = false) {
        D3D12_ROOT_PARAMETER params[14]{};
        D3D12_DESCRIPTOR_RANGE ranges[11]{};
        D3D12_STATIC_SAMPLER_DESC samplers[5]{};
        const UINT count = compute ? 2 : 4;
        const auto visibility = compute ? D3D12_SHADER_VISIBILITY_ALL : D3D12_SHADER_VISIBILITY_PIXEL;
        for (UINT i = 0; i < count; ++i) {
            const bool uav = compute && i == 1;
            ranges[i] = {uav ? D3D12_DESCRIPTOR_RANGE_TYPE_UAV : D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1,
                         uav ? 0 : i, 0, 0};
            params[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[i].DescriptorTable = {1, &ranges[i]};
            params[i].ShaderVisibility = visibility;
            auto &s = samplers[i];
            s.ShaderRegister = i;
            s.ShaderVisibility = visibility;
            s.Filter = (!compute && (i == 1 || i == 2)) ? D3D12_FILTER_MIN_MAG_MIP_POINT
                                                        : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            // Sky longitudes wrap. The sea mask in the same register uses Load.
            if (!compute && !post && !i)
                s.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            if (post)
                s.Filter = i ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
            s.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            s.MaxAnisotropy = 1;
            s.MaxLOD = D3D12_FLOAT32_MAX;
        }
        params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        D3D12_ROOT_SIGNATURE_DESC desc{};
        if (ray) {
            for (UINT i = 0; i < 2; ++i) {
                auto &p = params[5 + i];
                p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
                p.Descriptor = {4 + i, 0};
                p.ShaderVisibility = visibility;
            }
            // t6 = block atlas, space1 = packed mesh streams, space2 = color pages.
            ranges[4] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 6, 0, 0};
            ranges[5] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, DxrScene::MaxMeshes, 0, 1, 0};
            ranges[6] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT(MaxMeshes), 0, 2, 0};
            for (UINT i = 7; i < 10; ++i)
                ranges[i] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, i, 0, 0};
            for (UINT i = 0; i < 6; ++i) {
                auto &p = params[7 + i];
                p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                p.DescriptorTable = {1, &ranges[4 + i]};
                p.ShaderVisibility = visibility;
            }
            samplers[4] = samplers[3];
            samplers[4].ShaderRegister = 4;
        }
        // The scene shader reads markers through Load (no static sampler).
        // DXR reserves t4..t9 for acceleration structures and lighting.
        if (!post && !compute) {
            ranges[10] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, ray ? 10u : 4u, 0, 0};
            auto &p = params[ray ? 13 : 5];
            p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p.DescriptorTable = {1, &ranges[10]};
            p.ShaderVisibility = visibility;
        }
        desc.NumParameters = compute ? 2 : post ? 5 : ray ? 14 : 6;
        desc.pParameters = params;
        desc.NumStaticSamplers = compute ? 1 : ray ? 5 : 4;
        desc.pStaticSamplers = samplers;
        if (!compute)
            desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        ComPtr<ID3DBlob> binary;
        verify(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &binary, nullptr),
               "signature");
        verify(device->CreateRootSignature(0, binary->GetBufferPointer(), binary->GetBufferSize(),
                                           IID_PPV_ARGS(&result)),
               "root signature");
    }
    void createPipeline() {
        signature(false, root);
#ifdef WB_DXR
        if (rayScene) {
            try {
                signature(false, rayRoot, false, true);
                canTrace = true;
            } catch (const Failure &e) {
                qWarning() << "DXR signature unavailable" << Qt::hex << unsigned(e.hr);
            }
        }
#endif
        signature(true, computeRoot);
        signature(false, postRoot, true);
        const auto cs = compile(MipHlsl, sizeof(MipHlsl) - 1, "mipmap", "main", "cs_5_0");
        D3D12_COMPUTE_PIPELINE_STATE_DESC mip{};
        mip.pRootSignature = computeRoot.Get();
        mip.CS = {cs->GetBufferPointer(), cs->GetBufferSize()};
        verify(device->CreateComputePipelineState(&mip, IID_PPV_ARGS(&mipPipeline)), "mipmap PSO");
        const D3D12_INPUT_ELEMENT_DESC layout[] = {
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, x),
             D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, nx),
             D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(Vertex, r),
             D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 3, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, u),
             D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 4, DXGI_FORMAT_R32G32B32_FLOAT, 1, 0, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA,
             1}};
        auto make = [&](Pass pass, const ComPtr<ID3DBlob> &vs, const ComPtr<ID3DBlob> &ps) {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC state{};
            if (pass != SkyDome && pass != Post)
                state.InputLayout = {layout, UINT(std::size(layout))};
            state.pRootSignature = pass == Post ? postRoot.Get() : root.Get();
            state.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
            state.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
            state.PrimitiveTopologyType = pass == BoundsLines ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE
                                                              : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            state.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            state.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            state.RasterizerState.DepthClipEnable = TRUE;
            state.DepthStencilState.DepthEnable = pass != SkyDome && pass != Post;
            state.DepthStencilState.DepthWriteMask =
                (pass == Opaque || pass == Shadow) ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
            state.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
            auto &blend = state.BlendState.RenderTarget[0];
            blend.RenderTargetWriteMask =
                D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
            blend.BlendEnable = pass == Transparent || pass == WaterPass || pass == BoundsLines || pass == BoundsFill;
            blend.SrcBlend = D3D12_BLEND_SRC_ALPHA;
            blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            blend.SrcBlendAlpha = D3D12_BLEND_ONE;
            blend.DestBlendAlpha = D3D12_BLEND_ZERO;
            state.SampleMask = UINT_MAX;
            state.SampleDesc.Count = state.NumRenderTargets = 1;
            state.RTVFormats[0] = pass == Shadow ? DXGI_FORMAT_R32_FLOAT : Format;
            state.DSVFormat = DXGI_FORMAT_D32_FLOAT;
            const HRESULT created = device->CreateGraphicsPipelineState(&state, IID_PPV_ARGS(&pipelines[pass]));
            if (FAILED(created)) qWarning() << "DX12 failed graphics pass" << int(pass);
            verify(created, "graphics PSO");
            if (pass != Shadow && pass != Post) {
                state.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
                // The opaque shader writes linear eye depth into A. Bounds,
                // water and glass must blend RGB only, preserving that opaque depth.
                if (!blend.BlendEnable)
                    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
                verify(device->CreateGraphicsPipelineState(&state, IID_PPV_ARGS(&linearPipelines[pass])),
                       "linear depth PSO");
            }
#ifdef WB_DXR
            if (canTrace && pass <= WaterPass) {
                const D3D12_SHADER_BYTECODE code[] = {{dxil::voxel, sizeof(dxil::voxel)},
                    {dxil::transparent, sizeof(dxil::transparent)}, {dxil::water, sizeof(dxil::water)}};
                state.pRootSignature = rayRoot.Get();
                state.VS = {dxil::vertex, sizeof(dxil::vertex)};
                state.PS = code[pass];
                if (pass == Opaque) {
                    auto indirect = state;
                    indirect.NumRenderTargets = 2;
                    indirect.RTVFormats[1] = indirect.RTVFormats[0];
                    indirect.PS = {dxil::irradiance, sizeof(dxil::irradiance)};
                    const HRESULT hr = device->CreateGraphicsPipelineState(&indirect, IID_PPV_ARGS(&irradiancePipeline));
                    if (FAILED(hr)) qWarning() << "DXR indirect lighting unavailable" << Qt::hex << unsigned(hr);
                }
                for (int linear : {1, 0}) {
                    if (!linear) {
                        state.RTVFormats[0] = Format;
                        blend.RenderTargetWriteMask = 7;
                    }
                    HRESULT result = device->CreateGraphicsPipelineState(&state,
                        IID_PPV_ARGS(&rayPipelines[linear][pass]));
                    if (FAILED(result)) {
                        qWarning() << "DXR pipeline disabled" << int(pass) << Qt::hex << unsigned(result);
                        canTrace = false;
                        break;
                    }
                }
            }
#endif
        };
        const auto vs = shader("voxel.vert");
        make(Opaque, vs, shader("voxel.frag", {6, 3, 2, 1, 7}));
        make(Transparent, vs, shader("transparent.frag", {6, 3, 2, 1, 7}));
        make(WaterPass, vs, shader("water.frag", {6, 3, 2, 4, 7}));
        make(SkyDome, shader("sky.vert"), shader("sky.frag", {5}));
        make(Shadow, shader("shadow.vert"), shader("shadow.frag", {1}));
        make(Post, shader("outline.vert"), shader("navigation.frag", {1, 2}));
        make(BoundsLines, shader("bounds.vert"), shader("bounds.frag"));
        make(BoundsFill, shader("bounds.vert"), shader("bounds.frag"));
    }
    void barrier(ID3D12Resource *resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after,
                 UINT subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
        auto b = transition(resource, before, after);
        b.Transition.Subresource = subresource;
        commands->ResourceBarrier(1, &b);
    }
    // All subresources start in the same state. Each mip is read only after
    // its predecessor's UAV writes have been transitioned to SRV reads.
    void mips(ID3D12Resource *resource, D3D12_RESOURCE_STATES before) {
        const auto desc = resource->GetDesc();
        if (desc.MipLevels > 1) {
            if (mipCursor + 2 * (desc.MipLevels - 1) > FirstRaw)
                throw Failure{E_BOUNDS, "mipmap descriptors"};
            commands->SetComputeRootSignature(computeRoot.Get());
            commands->SetPipelineState(mipPipeline.Get());
            barrier(resource, before, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, 0);
            for (UINT i = 1; i < desc.MipLevels; ++i) {
                barrier(resource, before, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, i);
                D3D12_SHADER_RESOURCE_VIEW_DESC src{};
                src.Format = desc.Format;
                src.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                src.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                src.Texture2D.MipLevels = 1;
                src.Texture2D.MostDetailedMip = i - 1;
                device->CreateShaderResourceView(resource, &src, cpu(mipCursor));
                commands->SetComputeRootDescriptorTable(0, gpu(mipCursor++));
                D3D12_UNORDERED_ACCESS_VIEW_DESC dest{};
                dest.Format = desc.Format;
                dest.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                dest.Texture2D.MipSlice = i;
                device->CreateUnorderedAccessView(resource, nullptr, &dest, cpu(mipCursor));
                commands->SetComputeRootDescriptorTable(1, gpu(mipCursor++));
                commands->Dispatch((std::max)(1u, ((UINT(desc.Width) >> i) + 7) / 8u),
                                   (std::max)(1u, ((desc.Height >> i) + 7) / 8u), 1);
                ++stats.mipDispatches;
                barrier(resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, i);
            }
            before = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        }
        barrier(resource, before, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    void release(Texture &t) {
        if (t.slot >= FirstSurface)
            freeViews.push_back(t.slot);
        stats.textureBytes -= t.allocated;
        t = {};
    }
    bool pending() {
        ++stats.pending;
        return false;
    }
    bool drop(Limit reason = Limit::Draw) {
        if (stats.limit == Limit::None)
            stats.limit = reason;
        ++stats.frameDropped;
        return false;
    }

    bool stream(Texture &t, UINT slot, qint64 key, const uchar *data, UINT w, UINT h, UINT step, UINT pitch,
                DXGI_FORMAT format, bool generateMips) {
        if (t.key != key)
            release(t);
        if (t.ready)
            return true;
        if (!w || !h || w > 16384 || h > 16384 || pitch < w * step || !data)
            return drop();
        const UINT stride = alignUp(w * step, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
        const UINT offset = alignUp(cursor, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        const UINT rows = (std::min)(h - t.rows, offset < streamLimit ? (streamLimit - offset) / stride : 0u);
        if (!rows)
            return pending();
        // A texture begun in an earlier frame can finish without consuming a
        // creation slot. Keep descriptor space for the reflection pass, too.
        if (generateMips && rows == h - t.rows &&
            mipCursor + 2 * (MaxMipLevels + std::bit_width((std::max)(w, h)) - 1) > FirstRaw)
            return pending();
        if (!t.gpu) {
            if (creations >= MaxNewResources)
                return pending();
            auto levels = generateMips ? std::bit_width((std::max)(w, h)) : 1u;
            auto flags = levels > 1 ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
            const auto desc = imageDesc(w, h, format, flags, levels);
            const auto bytes = device->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
            if (bytes > textureBudget - stats.textureBytes)
                return drop(Limit::Texture);
            if (slot == FirstSurface && freeViews.empty())
                return drop();
            const auto props = heap();
            verify(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc,
                                                   D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                   IID_PPV_ARGS(&t.gpu)),
                   "material texture");
            ++creations;
            t.allocated = bytes;
            stats.textureBytes += bytes;
            t.key = key;
            t.slot = slot;
            if (slot == FirstSurface) {
                t.slot = freeViews.back();
                freeViews.pop_back();
            }
        }
        for (UINT i = 0; i < rows; ++i)
            std::memcpy(mapped + offset + i * stride, data + size_t(t.rows + i) * pitch, w * step);
        D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
        src.pResource = upload.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint = {offset, {format, w, rows, 1, stride}};
        dst.pResource = t.gpu.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        commands->CopyTextureRegion(&dst, 0, t.rows, 0, &src, nullptr);
        t.rows += rows;
        cursor = offset + rows * stride;
        if (t.rows < h)
            return pending();
        mips(t.gpu.Get(), D3D12_RESOURCE_STATE_COPY_DEST);
        device->CreateShaderResourceView(t.gpu.Get(), nullptr, cpu(t.slot));
        ++stats.textureUploads;
        t.ready = true;
        return true;
    }
    bool image(Texture &t, UINT slot, const QImage &src) {
        if (t.key == src.cacheKey() && t.ready)
            return true;
        const bool fp = src.format() == QImage::Format_RGBA32FPx4;
        // CPU producers use straight RGBA. Avoid interpreting a BGRA or
        // premultiplied texture as straight RGBA, or reading past a short row.
        if ((!fp && src.format() != QImage::Format_RGBA8888) || src.bytesPerLine() > UINT_MAX ||
            src.bytesPerLine() < 0) {
            release(t);
            return drop();
        }
        return stream(t, slot, src.cacheKey(), src.constBits(), src.width(), src.height(), fp ? 16 : 4,
                      UINT(src.bytesPerLine()), fp ? DXGI_FORMAT_R32G32B32A32_FLOAT : Format, slot != Sky);
    }
    void recycle(Buffer &buffer) {
        const auto bytes = buffer.allocated;
        stats.residentBytes -= bytes;
        if (bytes && bytes <= 8 * MiB && bytes == buffer.gpu->GetDesc().Width &&
            spareBytes + bytes <= (std::min)(uint64_t(64 * MiB), geometryBudget / 16)) {
            spare.emplace(bytes, std::move(buffer.gpu));
            spareBytes += bytes;
        }
        buffer = {};
    }
    bool uploadGeometry(Buffer &r, const ChunkMesh &mesh, bool water, std::vector<Buffer *> &cold) {
        const size_t size = water ? mesh.water.size() * sizeof(Vertex)
                                  : (mesh.opaque.size() + mesh.transparent.size()) * sizeof(Vertex) +
                                        mesh.gpuIndexBytes();
        if (!size || (r.total && size != r.total))
            return drop();
        if (size > geometryBudget || size > UINT_MAX - (D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT - 1))
            return drop(Limit::Geometry);
        r.usedFrame = stats.frames + 1;
        if (r.uploaded == size) {
            ++stats.reuses;
            return true;
        }
        if (cursor == streamLimit)
            return pending();
        if (!r.gpu) {
            if (creations >= MaxNewResources)
                return pending();
            // D3D12 charges committed buffers in 64 KiB units regardless
            // of stream length. Use the entire allocation for the next cutout.
            const UINT capacity = alignUp(UINT(size), D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
            while (!cold.empty() && capacity > geometryBudget - stats.residentBytes) {
                recycle(*cold.back());
                cold.pop_back();
            }
            auto reuse = spare.find(capacity);
            uint64_t bytes = capacity;
            if (reuse != spare.end()) {
                r.gpu = std::move(reuse->second);
                spareBytes -= reuse->first;
                spare.erase(reuse);
                ++stats.recycled;
            } else {
                const auto desc = bufferDesc(capacity);
                bytes = device->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
                if (bytes > geometryBudget - stats.residentBytes || bytes > UINT_MAX)
                    return drop(Limit::Geometry);
                trimSpare(geometryBudget - stats.residentBytes - bytes);
                const auto props = heap();
                verify(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc,
                                                       D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                       IID_PPV_ARGS(&r.gpu)),
                       "mesh buffer");
                ++creations;
            }
            r.generation = ++generation;
            r.optical = !water && std::ranges::any_of(mesh.transparent, [](const auto &v) {
                return v.a == Vertex::IceSurface || v.a == Vertex::GlassSurface;
            });
            r.total = UINT(size);
            r.allocated = UINT(bytes);
            stats.residentBytes += bytes;
        }
        // The buffer is not made drawable until this stream is complete.
        // A canceled snapshot can be evicted safely after the consumer fence.
        const UINT bytes = (std::min)(UINT(size) - r.uploaded, streamLimit - cursor);
        UINT start = 0;
        auto chunk = [&](const auto &v) {
            const UINT end = start + UINT(v.size() * sizeof(v[0]));
            const UINT lo = (std::max)(start, r.uploaded), hi = (std::min)(end, r.uploaded + bytes);
            if (lo < hi)
                std::memcpy(mapped + cursor + (lo - r.uploaded),
                            reinterpret_cast<const uint8_t *>(v.data()) + (lo - start), hi - lo);
            start = end;
        };
        if (water) {
            chunk(mesh.water);
        } else {
            chunk(mesh.opaque);
            chunk(mesh.transparent);
        }
        if (!water && !ChunkMesh::shortIndices(mesh.opaque.size())) {
            chunk(mesh.opaqueIndices);
        } else if (!water && r.uploaded + bytes > start && !mesh.opaqueIndices.empty()) {
            // All producer offsets are even. Pack just the range covered by
            // this frame, including when a page spans several submissions.
            const UINT lo = (std::max)(start, r.uploaded);
            const UINT end = r.uploaded + bytes;
            if ((lo | end) & 1u) throw Failure{E_INVALIDARG, "index alignment"};
            auto *dst = reinterpret_cast<uint16_t *>(mapped + cursor + lo - r.uploaded);
            const auto *src = mesh.opaqueIndices.data() + (lo - start) / 2;
            std::copy_n(src, (end - lo) / 2, dst);
        }
        // Buffers decay to COMMON at ExecuteCommandLists boundaries.
        commands->CopyBufferRegion(r.gpu.Get(), r.uploaded, upload.Get(), cursor, bytes);
        cursor += bytes;
        r.uploaded += bytes;
        if (r.uploaded < size)
            return pending();
        barrier(r.gpu.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_INDEX_BUFFER |
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        ++stats.uploads;
        return true;
    }
    bool geometry(Range &range, const ChunkMesh &mesh, bool water, std::vector<Buffer *> &cold) {
        if ((!mesh.opaque.empty() || !mesh.transparent.empty()) &&
            !uploadGeometry(range.solid, mesh, false, cold))
            return false;
        return !water || mesh.water.empty() || uploadGeometry(range.water, mesh, true, cold);
    }

    UINT dynamic(const void *data, UINT bytes, UINT alignment = 256) {
        const UINT offset = alignUp(dynamicCursor, alignment);
        if (bytes > MaxDynamicBytes || offset > MaxDynamicBytes - bytes)
            throw Failure{E_BOUNDS, "dynamic data"};
        std::memcpy(mapped + FrameBytes + offset, data, bytes);
        dynamicCursor = offset + bytes;
        return UINT(FrameBytes) + offset;
    }
    // A color-only edit shares the immutable topology, but each page has an
    // independent lifetime. Duplicate draws (including previews) copy only once.
    static std::shared_ptr<const void> identity(const MeshPtr &m) {
        if (m->surfaceGeometry)
            return m->surfaceGeometry;
        return m;
    }
    void prepare(std::span<const MeshPtr> visible, std::span<const Draw> draws, const QImage *atlasImage,
                 const std::shared_ptr<const SeaExclusion> &sea, const QImage *skyImage, Scene &scene, const QImage *mapTint) {
        refreshBudget();
        stats.frameDropped = visible.size() > MaxMeshes ? visible.size() - MaxMeshes : 0;
        stats.limit = stats.frameDropped ? Limit::Draw : Limit::None;
        stats.pending = stats.visibleMeshes = stats.drawnMeshes = 0;
        stats.effectMeshes = stats.drawnEffectMeshes = 0;
        visible = visible.first((std::min)(visible.size(), MaxMeshes));
        items.clear();
        items.reserve(MaxMeshes);
        blended.clear();
        std::set<qint64> kept;
        const auto frame = stats.frames + 1;
        const auto needsColor = [&](uint8_t passes) {
            // Near casters are also ray inputs. Far shadows sample the block
            // atlas for cutouts but never sample a terrain color page.
            return (passes & MainPass) || (canTrace && (passes & (RayPass | NearShadowPass))) ||
                   (scene[126] > .5f && (passes & ReflectionPass));
        };
        for (size_t i = 0; i < visible.size(); ++i) {
            const auto &mesh = visible[i];
            if (mesh) {
                const auto key = identity(mesh);
                auto it = resident.find(key.get());
                const Draw draw = i < draws.size() ? draws[i] : Draw{};
                if (it != resident.end() && !it->second.identity.expired()) {
                    auto &range = it->second;
                    range.usedFrame = frame;
                    if (draw.passes != Preload)
                        range.solid.usedFrame = frame;
                    if ((draw.passes & MainPass) && draw.water)
                        range.water.usedFrame = frame;
                }
                if (!mesh->surfaceColors.isNull() &&
                    (needsColor(draw.passes) || stats.textureBytes < textureBudget * 3 / 4))
                    kept.insert(mesh->surfaceColors.cacheKey());
            }
        }
        // Do not thrash water at the frustum boundary. Only keep recent
        // streams of still-submitted meshes, and never pin them ahead of a
        // real draw. Map values are stable until the next prepare().
        std::vector<Buffer *> cold;
        uint64_t coldBytes = 0;
        const auto coldLimit = (std::min)(uint64_t(64 * MiB), geometryBudget / 16);
        for (auto it = resident.begin(); it != resident.end();) {
            auto &range = it->second;
            if (range.usedFrame != frame) {
                recycle(range.solid);
                recycle(range.water);
                it = resident.erase(it);
                continue;
            }
            for (auto *buffer : {&range.solid, &range.water}) {
                if (!buffer->gpu || buffer->usedFrame == frame)
                    continue;
                if (frame - buffer->usedFrame > 16 || coldBytes + buffer->allocated > coldLimit)
                    recycle(*buffer);
                else {
                    cold.push_back(buffer);
                    coldBytes += buffer->allocated;
                }
            }
            ++it;
        }
        if (resident.empty() && std::ranges::none_of(visible, [](const auto &m) { return bool(m); }))
            trimSpare(0);
        for (auto it = pages.begin(); it != pages.end();) {
            if (kept.contains(it->first))
                ++it;
            else {
                release(it->second);
                it = pages.erase(it);
            }
        }
        if (!image(white, White, fallback))
            throw Failure{E_FAIL, "fallback texture"};
        // Optional resources which are absent this frame must release their
        // budgets before streaming their replacements.
        if (!atlasImage || atlasImage->isNull())
            release(atlas);
        if (!skyImage || skyImage->isNull() || scene[140] < .5f)
            release(sky);
        if (!mapTint || mapTint->isNull() || scene[24]>=0) {
            release(tint);
            if (scene[24]<0) scene[24]=0;
        } else if (!stream(tint, Tint, mapTint->cacheKey(), mapTint->constBits(), mapTint->width(),
                           mapTint->height(), 4, UINT(mapTint->bytesPerLine()), Format, false)) {
            scene[24]=0; // Never index incomplete tables while streaming.
        }
        if (!sea || maskKey.lock() != sea) {
            release(mask);
            maskKey = sea;
        }
        if (atlasImage && !atlasImage->isNull())
            image(atlas, Atlas, *atlasImage);
        scene[166] = atlas.ready ? float(atlasImage->width()) : 1.f;
        if (sea) {
            if (sea->stride <= 0 || sea->depth <= 0 || qint64(sea->stride) * sea->depth > sea->bits.size())
                drop();
            else
                stream(mask, Sea, 1, reinterpret_cast<const uchar *>(sea->bits.constData()), sea->stride,
                       sea->depth, 1, sea->stride, DXGI_FORMAT_R8_UNORM, false);
        }
        scene[19] = mask.ready ? 1.f : 0.f;
        if (scene[140] > .5f && (!skyImage || skyImage->isNull() || !image(sky, Sky, *skyImage))) {
            if (!skyImage || skyImage->isNull())
                drop();
            scene[140] = 0;
        }
        const QVector3D camera(scene[16], scene[17], scene[18]);
        UINT remaining = UINT(MaxInstances);
        const Offset zero{};
        const UINT origin = dynamic(&zero, sizeof zero, 4);
        for (size_t i = 0; i < visible.size(); ++i) {
            if (!visible[i])
                continue;
            const auto &mesh = *visible[i];
            const Draw draw = i < draws.size() ? draws[i] : Draw{};
            const bool main = draw.passes & MainPass;
            const bool effect = (canTrace && (draw.passes & RayPass)) || (scene[126] > .5f && (draw.passes & ReflectionPass)) ||
                                (scene[128] > .5f && (draw.passes & (NearShadowPass | FarShadowPass)));
            const bool useAlpha = !mesh.transparent.empty() && (main ||
                (canTrace && (draw.passes & RayPass)) || (scene[126] > .5f && (draw.passes & ReflectionPass)));
            if ((!main && !effect) ||
                (mesh.opaque.empty() && !useAlpha && !(main && draw.water && !mesh.water.empty())))
                continue;
            if (main)
                ++stats.visibleMeshes;
            else
                ++stats.effectMeshes;
            const size_t count = (std::max)(size_t(1), draw.offsets.size());
            if (count > remaining) {
                drop();
                continue;
            }
            remaining -= UINT(count);
            const auto id = identity(visible[i]);
            auto &range = resident[id.get()];
            range.identity = id;
            range.usedFrame = stats.frames + 1;
            if (!geometry(range, mesh, main && draw.water, cold))
                continue;
            UINT colorSlot = atlas.ready ? Atlas : White;
            if (!mesh.surfaceColors.isNull() && needsColor(draw.passes)) {
                auto &page = pages[mesh.surfaceColors.cacheKey()];
                if (!image(page, FirstSurface, mesh.surfaceColors))
                    continue;
                colorSlot = page.slot;
            }
            auto add = [&](const Draw &object, UINT offset, UINT instances) {
                auto &it = items.emplace_back(Item{&mesh, &range, colorSlot, object, offset, instances});
                if (main && (it.hasWater() || !mesh.transparent.empty())) {
                    it.distance = (object.transform.map(mesh.center) - camera).lengthSquared();
                    blended.push_back(&it);
                }
            };
            // Qt's object transform branch does not consume per-instance
            // offsets. Preserve object-local placement if both are supplied.
            if (!draw.offsets.empty() && !draw.transform.isIdentity()) {
                if (count > MaxMeshes - items.size()) {
                    drop();
                    continue;
                }
                for (const auto &p : draw.offsets) {
                    auto model = draw.transform;
                    model.translate(p[0], p[1], p[2]);
                    add(Draw{model, {}, draw.water, draw.passes}, origin, 1);
                }
            } else {
                if (items.size() >= MaxMeshes) {
                    drop();
                    continue;
                }
                const UINT offset = draw.offsets.empty()
                                        ? origin
                                        : dynamic(draw.offsets.data(), UINT(draw.offsets.size_bytes()), 4);
                add(draw, offset, UINT(count));
            }
            if (main)
                ++stats.drawnMeshes;
            else
                ++stats.drawnEffectMeshes;
        }
        // Current draws own the entire budget. Opportunistic copies for the
        // next camera patch cannot suppress the current image or its shadows.
        if (sameFrame && !stats.pending && !stats.frameDropped && stats.completeCopies &&
            !draws.empty() && draws.back().passes == Preload) {
            cold.clear(); // A preload may itself resume one of the cold buffers.
            streamLimit = (std::min)(UINT(FrameBytes), cursor + 4 * MiB);
            for (size_t i = (std::min)(draws.size(), visible.size()); i && draws[i-1].passes == Preload; --i) {
                if (cursor == streamLimit || creations >= MaxNewResources ||
                    stats.residentBytes + 16 * MiB > geometryBudget || stats.textureBytes + 8 * MiB > textureBudget)
                    break;
                const auto &mesh = visible[i-1];
                if (!mesh) continue;
                const auto id = identity(mesh);
                auto &range = resident[id.get()];
                range.identity = id;
                range.usedFrame = stats.frames + 1;
                if (geometry(range, *mesh, draws[i-1].water, cold) && !mesh->surfaceColors.isNull())
                    image(pages[mesh->surfaceColors.cacheKey()], FirstSurface, mesh->surfaceColors);
            }
            stats.pending = stats.frameDropped = 0;
            stats.limit = Limit::None;
        }
        std::stable_sort(blended.begin(), blended.end(),
                         [](const auto *a, const auto *b) { return a->distance > b->distance; });
    }
    void traceScene(const Scene &scene, const QImage *atlasImage) {
        stats.dxrReady = canTrace;
        renderedRays = false;
        rayFrame = {};
        if (!canTrace) return;
        rayInputs.clear();
        rayInputs.reserve(items.size());
        for (const auto &item : items) {
            if ((item.mesh->opaque.empty() && item.mesh->transparent.empty()) ||
                !(item.draw.passes & (MainPass | RayPass | NearShadowPass))) continue;
            const UINT page = item.colorSlot < FirstSurface ? 0 : item.colorSlot - FirstSurface + 1;
            rayInputs.push_back({item.range->solid.gpu.Get(), item.mesh, item.draw.transform, item.draw.offsets, page,
                                 item.range->solid.generation});
        }
        rayFrame = rayScene->build(commands.Get(), rayInputs, QVector3D(scene[16], scene[17], scene[18]),
                                   cpu(FirstRaw), viewStride, atlas.ready ? atlasImage : nullptr);
        stats.rayBytes = rayFrame.bytes;
        stats.rayInstances = rayFrame.instances;
        stats.rayTriangles = rayFrame.triangles;
        stats.rayBuilt += rayFrame.built;
        stats.rayReused += rayFrame.reused;
        stats.rayPending = rayFrame.pending;
        stats.raySkipped = rayFrame.skipped;
    }
    void bindSurface(bool ray, const Scene &scene) {
        commands->SetGraphicsRootSignature(ray ? rayRoot.Get() : root.Get());
        commands->SetGraphicsRootDescriptorTable(0, gpu(mask.ready ? Sea : White));
        commands->SetGraphicsRootDescriptorTable(ray ? 13 : 5, gpu(tint.ready ? Tint : White));
        commands->SetGraphicsRootDescriptorTable(1, gpu(scene[128] > .5f ? Far : White));
        commands->SetGraphicsRootDescriptorTable(2, gpu(scene[128] > .5f ? Near : White));
        if (ray) {
            commands->SetGraphicsRootShaderResourceView(5, rayFrame.tlas);
            commands->SetGraphicsRootShaderResourceView(6, rayFrame.metadata);
            commands->SetGraphicsRootDescriptorTable(7, gpu(atlas.ready ? Atlas : White));
            commands->SetGraphicsRootDescriptorTable(8, gpu(FirstRaw));
            commands->SetGraphicsRootDescriptorTable(9, gpu(FirstSurface));
            commands->SetGraphicsRootDescriptorTable(10, gpu(useIrradiance ? LightPage : White));
            commands->SetGraphicsRootDescriptorTable(11, gpu(useIrradiance ? SurfacePage : White));
            commands->SetGraphicsRootDescriptorTable(12, gpu(sky.ready ? Sky : White));
        }
    }
    void begin(UINT index) {
        auto &t = targets[index];
        barrier(t.color.Get(),
                index == Frame || (engine && index == Linear) ? D3D12_RESOURCE_STATE_COMMON
                                                               : D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                D3D12_RESOURCE_STATE_RENDER_TARGET);
        const auto color = colorView(index), z = depthView(index);
        commands->OMSetRenderTargets(1, &color, FALSE, &z);
        // Match the editor background even without a sky or a post pass.
        // Only the linear target carries depth (zero for the background).
        const float one[] = {1, 0, 0, 1};
        const float background[] = {32.f / 255, 44.f / 255, 59.f / 255, index == Linear ? 0.f : 1.f};
        const bool shadow = index == CloseCascade || index == DistantCascade;
        commands->ClearRenderTargetView(color, shadow ? one : background, 0, nullptr);
        commands->ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
        const D3D12_VIEWPORT vp{0, 0, float(t.w), float(t.h), 0, 1};
        const D3D12_RECT rect{0, 0, LONG(t.w), LONG(t.h)};
        commands->RSSetViewports(1, &vp);
        commands->RSSetScissorRects(1, &rect);
        commands->SetGraphicsRootSignature(root.Get());
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        for (UINT i = 0; i < 4; ++i)
            commands->SetGraphicsRootDescriptorTable(i, gpu(White));
    }
    void end(UINT index) {
        const auto &t = targets[index];
        if (index == Frame || (engine && index == Linear))
            barrier(t.color.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
        else
            mips(t.color.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    void constants(UINT address) {
        commands->SetGraphicsRootConstantBufferView(4, upload->GetGPUVirtualAddress() + address);
    }
    void submit(const Item &item, Pass pass) {
        const auto &mesh = *item.mesh;
        const UINT a = UINT(mesh.opaque.size() * sizeof(Vertex));
        const UINT b = UINT(mesh.transparent.size() * sizeof(Vertex));
        const UINT c = UINT(mesh.water.size() * sizeof(Vertex));
        const auto &buffer = pass == WaterPass ? item.range->water : item.range->solid;
        const auto base = buffer.gpu->GetGPUVirtualAddress();
        const UINT offset = pass == Transparent ? a : 0;
        const UINT bytes = pass == Transparent ? b : pass == WaterPass ? c : a;
        const D3D12_VERTEX_BUFFER_VIEW inputs[] = {
            {base + offset, bytes, sizeof(Vertex)},
            {upload->GetGPUVirtualAddress() + item.first, UINT(item.count * sizeof(Offset)), sizeof(Offset)}};
        commands->IASetVertexBuffers(0, 2, inputs);
        if ((pass == Shadow || pass == Opaque) && !mesh.opaqueIndices.empty()) {
            const D3D12_INDEX_BUFFER_VIEW indices{base + a + b, UINT(mesh.gpuIndexBytes()),
                ChunkMesh::shortIndices(mesh.opaque.size()) ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT};
            commands->IASetIndexBuffer(&indices);
            commands->DrawIndexedInstanced(UINT(mesh.opaqueIndices.size()), item.count, 0, 0, 0);
        } else
            commands->DrawInstanced(bytes / sizeof(Vertex), item.count, 0, 0);
        ++stats.drawCalls;
    }
    bool refreshEffect(UINT i) {
        const bool draw = !versions[i] || cached[i] != versions[i];
        cached[i] = versions[i];
        return draw;
    }
    void shadows(Scene &scene, UINT id) {
        const bool close = id == CloseCascade;
        const UINT index = close ? 129 : 164;
        // Keep the cascade size stable even when available memory fluctuates.
        const bool largeAdapter = !dedicatedBytes || dedicatedBytes >= (8ull << 30);
        const unsigned limit = close && !canTrace && largeAdapter ? 4096u : 2048u;
        const UINT size = UINT(1.f / std::clamp(scene[index], 1.f / limit, 1.f / 64.f) + .5f);
        scene[index] = 1.f / size;
        if (!refreshEffect(close ? 0 : 1) && targets[id].w == size) return;
        createTarget(id, size, size);
        begin(id);
        commands->SetPipelineState(pipelines[Shadow].Get());
        const auto mvp = clipFromTexture(scene.data() + (close ? 76 : 92));
        const UINT common = dynamic(mvp.constData(), 64);
        for (const auto &it : items) {
            if (!(it.draw.passes & (close ? NearShadowPass : FarShadowPass)) || it.mesh->opaque.empty())
                continue;
            constants(it.draw.transform.isIdentity() ? common
                                                     : dynamic((mvp * it.draw.transform).constData(), 64));
            commands->SetGraphicsRootDescriptorTable(
                0, gpu(it.mesh->surfaceColors.isNull() ? it.colorSlot : White));
            submit(it, Shadow);
            ++stats.shadowDraws;
        }
        end(id);
    }
    void indirectLight(Scene &scene) {
        useIrradiance = false;
        if (!scene[33] || scene[51] < .5f || !irradiancePipeline || !rayFrame.tlas || !rayFrame.metadata) {
            scene[33] = 0;
            return;
        }
        // Trace one receiver for every 4x4 pixels. Limit the pass to the
        // actual near set, including geometry crossing the radius boundary.
        const UINT w = (width + 3) / 4, h = (height + 3) / 4;
        createTarget(Irradiance, w, h);
        createTarget(Receiver, w, h);
        scene[34] = float(w) / width;
        scene[35] = float(h) / height;
        const auto common = dynamic(scene.data(), sizeof scene);
        const float zero[4]{};
        for (const UINT i : {Irradiance, Receiver}) {
            barrier(targets[i].color.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    D3D12_RESOURCE_STATE_RENDER_TARGET);
            commands->ClearRenderTargetView(colorView(i), zero, 0, nullptr);
        }
        const auto color = colorView(Irradiance), z = depthView(Irradiance);
        commands->OMSetRenderTargets(2, &color, TRUE, &z);
        commands->ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
        const D3D12_VIEWPORT vp{0, 0, float(w), float(h), 0, 1};
        const D3D12_RECT rect{0, 0, LONG(w), LONG(h)};
        commands->RSSetViewports(1, &vp);
        commands->RSSetScissorRects(1, &rect);
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        bindSurface(true, scene);
        commands->SetPipelineState(irradiancePipeline.Get());
        const QVector3D eye(scene[16],scene[17],scene[18]);
        for (auto &it : items) {
            if (!(it.draw.passes & MainPass) || it.mesh->opaque.empty()) continue;
            if (it.draw.transform.isIdentity() && it.draw.offsets.empty()) {
                const auto lo = it.mesh->lower, hi = it.mesh->upper;
                const auto half = (hi-lo)*.5f;
                const auto center = half.isNull() ? it.mesh->center : lo + half;
                if ((center-eye).lengthSquared() > (44.f+half.length())*(44.f+half.length())) continue;
            }
            if (it.draw.transform.isIdentity()) constants(common);
            else {
                auto object = scene;
                object[165] = 1;
                std::memcpy(object.data()+168, it.draw.transform.constData(), 64);
                constants(dynamic(object.data(),sizeof object));
            }
            commands->SetGraphicsRootDescriptorTable(3, gpu(it.colorSlot));
            submit(it, Opaque);
            ++stats.rayDraws;
        }
        for (const UINT i : {Irradiance,Receiver})
            barrier(targets[i].color.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        useIrradiance = true;
    }
    void postProcess(const std::array<float, 24> &post) {
        begin(Frame);
        commands->SetGraphicsRootSignature(postRoot.Get());
        commands->SetPipelineState(pipelines[Post].Get());
        constants(dynamic(post.data(), sizeof post));
        for (UINT i = 0; i < 4; ++i)
            commands->SetGraphicsRootDescriptorTable(i, gpu(i < 2 ? SceneColor : White));
        commands->DrawInstanced(3, 1, 0, 0);
        ++stats.drawCalls;
        ++stats.postDraws;
        end(Frame);
    }
    void render(Scene scene, bool reflect, bool post = false, std::span<const Vertex> lines = {},
                std::span<const Vertex> fills = {}) {
        const UINT id = reflect ? Mirror : post ? Linear : Frame;
        const auto *scenePipelines = post ? linearPipelines : pipelines;
        if (post)
            createTarget(Linear, width, height);
        if (reflect) {
            const float scale = (std::min)(.5f, 1024.f / (std::max)(width, height));
            createTarget(Mirror, (std::max)(64u, UINT(width * scale)), (std::max)(64u, UINT(height * scale)));
            const auto view = clipFromTexture(scene.data() + 108);
            std::memcpy(scene.data(), view.constData(), 64);
            scene[17] = 2 * scene[147] - scene[17];
            scene[24] = scene[32] = 0;
            for (UINT row = 61; row < 76; row += 4)
                scene[row] = -scene[row];
            scene[127] = scene[147];
            scene[130] = 1;
            scene[146] = 0; // Mirror-camera distance is not submerged path length.
        }
        begin(id);
        const auto common = dynamic(scene.data(), sizeof scene);
        if (scene[51] > .5f) {
            commands->SetPipelineState(scenePipelines[SkyDome].Get());
            constants(common);
            commands->SetGraphicsRootDescriptorTable(0, gpu(sky.ready ? Sky : White));
            commands->DrawInstanced(3, 1, 0, 0);
            ++stats.skyDraws;
            ++stats.drawCalls;
        }
        const bool ray = !reflect && rayFrame.tlas && rayFrame.metadata;
        bindSurface(ray, scene);
        auto material = [&](Pass pass) {
            commands->SetPipelineState(ray ? rayPipelines[post][pass].Get() : scenePipelines[pass].Get());
        };
        material(Opaque);
        for (auto &it : items) {
            if (!(it.draw.passes & (reflect ? ReflectionPass : MainPass)))
                continue;
            it.uniform = common;
            if (!it.draw.transform.isIdentity()) {
                auto object = scene;
                if (object[24]>0) object[24]=0;
                object[165] = 1;
                std::memcpy(object.data() + 168, it.draw.transform.constData(), 64);
                it.uniform = dynamic(object.data(), sizeof object);
            }
            if (it.mesh->opaque.empty())
                continue;
            constants(it.uniform);
            commands->SetGraphicsRootDescriptorTable(3, gpu(it.colorSlot));
            submit(it, Opaque);
            if (ray && (useIrradiance || (scene[51] > .5f && scene[128] > .5f && scene[39] > 0))) {
                ++stats.rayDraws;
                renderedRays = true;
            }
            if (reflect)
                ++stats.reflectionDraws;
            else
                stats.instanceDraws += it.count;
        }
        if (reflect) {
            // The reflected solids have populated depth. Transmit through
            // optical faces once, without recursively drawing water into itself.
            reflectedAlpha.clear();
            for (const auto &it : items)
                if ((it.draw.passes & ReflectionPass) && !it.mesh->transparent.empty())
                    reflectedAlpha.push_back(&it);
            if (!reflectedAlpha.empty()) {
                const QVector3D eye(scene[16], scene[17], scene[18]);
                const auto depth = [&](const Item *it) {
                    return (it->draw.transform.map(it->mesh->center) - eye).lengthSquared();
                };
                std::stable_sort(reflectedAlpha.begin(), reflectedAlpha.end(),
                                 [&](const auto *a,const auto *b){ return depth(a) > depth(b); });
                material(Transparent);
                commands->SetGraphicsRootDescriptorTable(3, gpu(atlas.ready ? Atlas : White));
                for (const auto *it : reflectedAlpha) {
                    constants(it->uniform);
                    submit(*it, Transparent);
                    ++stats.reflectionDraws;
                }
            }
        }
        // Match Qt: depth-tested bounds go over opaque geometry and under
        // glass/water. Never write the depth buffer or the linear depth in A.
        if (!reflect && (!lines.empty() || !fills.empty())) {
            // Reserve capacity for the final post constants. A partial list
            // would both lose edges and make the consumer claim false success.
            constexpr UINT reserve = 1024;
            if ((lines.size() & 1) || fills.size() % 3 || dynamicCursor > MaxDynamicBytes - reserve ||
                lines.size() + fills.size() > (MaxDynamicBytes - reserve - dynamicCursor) / sizeof(Vertex)) {
                drop();
            } else {
                const auto base = upload->GetGPUVirtualAddress();
                const UINT bytes = UINT(lines.size_bytes() + fills.size_bytes());
                const UINT offset = lines.empty() ? dynamic(fills.data(), bytes, 4)
                                                  : dynamic(lines.data(), UINT(lines.size_bytes()), 4);
                if (!lines.empty() && !fills.empty()) dynamic(fills.data(), UINT(fills.size_bytes()), 4);
                const Offset zero{};
                const UINT instance = dynamic(&zero, sizeof zero, 4);
                const D3D12_VERTEX_BUFFER_VIEW inputs[] = {{base + offset, bytes, sizeof(Vertex)},
                                                           {base + instance, sizeof(Offset), sizeof(Offset)}};
                if (ray) commands->SetGraphicsRootSignature(root.Get());
                commands->SetPipelineState(scenePipelines[BoundsLines].Get());
                commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
                commands->IASetVertexBuffers(0, 2, inputs);
                constants(common);
                if (!lines.empty()) commands->DrawInstanced(UINT(lines.size()), 1, 0, 0);
                commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                if (!fills.empty()) {
                    commands->SetPipelineState(scenePipelines[BoundsFill].Get());
                    commands->DrawInstanced(UINT(fills.size()), 1, UINT(lines.size()), 0);
                    ++stats.drawCalls;
                }
                ++stats.lineDraws;
                ++stats.drawCalls;
            }
        }
        if (!reflect && !blended.empty()) {
            if (ray && (!lines.empty() || !fills.empty())) bindSurface(true, scene);
            material(WaterPass);
            commands->SetGraphicsRootDescriptorTable(3, gpu(scene[126] > .5f ? Reflection : White));
            for (auto it : blended)
                if (it->hasWater()) {
                    constants(it->uniform);
                    submit(*it, WaterPass);
                    if (ray && (scene[126] > .5f || (scene[128] > .5f && scene[39] > 0))) {
                        ++stats.rayDraws;
                        renderedRays = true;
                    }
                    ++stats.waterDraws;
                    stats.instanceDraws += it->count;
                }
            material(Transparent);
            commands->SetGraphicsRootDescriptorTable(3, gpu(atlas.ready ? Atlas : White));
            for (auto it : blended)
                if (!it->mesh->transparent.empty()) {
                    constants(it->uniform);
                    submit(*it, Transparent);
                    if (ray && (it->range->solid.optical || (scene[51] > .5f && scene[128] > .5f && scene[39] > 0))) {
                        ++stats.rayDraws;
                        renderedRays = true;
                    }
                    ++stats.transparentDraws;
                    stats.instanceDraws += it->count;
                }
        }
        end(id);
    }
    // Only touch reusable GPU resources after the previous consumer copy.
    // Returning false skips this update without stalling Qt's frame.
    bool ready(bool queueCopy = false) {
        if (!queueCopy) stats.waitMicros = 0;
        if (!submitted)
            return true;
        const uint64_t done = fence->GetCompletedValue();
        if (done == UINT64_MAX)
            throw Failure{DXGI_ERROR_DEVICE_REMOVED, "graphics fence"};
        if (done < submitted && !queueCopy) {
            if (!sameFrame || (submitted & 1)) return false;
            // Wait only if the preceding frame is still using the single
            // command allocator. Never let a device hang stall input forever.
            SharedHandle event;
            event.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!event.value) return false;
            verify(fence->SetEventOnCompletion(submitted, event.value), "reuse event");
            const auto start = std::chrono::steady_clock::now();
            const auto result = WaitForSingleObject(event.value, 32);
            stats.waitMicros = int(std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now()-start).count());
            if (result != WAIT_OBJECT_0) return false;
        }
        if (debug && !queueCopy) {
            bool error = false;
            for (UINT64 i = 0; i < debug->GetNumStoredMessagesAllowedByRetrievalFilter(); ++i) {
                SIZE_T size = 0;
                if (FAILED(debug->GetMessage(i, nullptr, &size)) || !size)
                    continue;
                std::vector<uint8_t> buffer(size);
                auto *msg = reinterpret_cast<D3D12_MESSAGE *>(buffer.data());
                if (SUCCEEDED(debug->GetMessage(i, msg, &size)) &&
                    msg->Severity <= D3D12_MESSAGE_SEVERITY_WARNING) {
                    std::fprintf(stderr, "DX12 validation %u: %s\n", unsigned(msg->ID), msg->pDescription);
                    error |= msg->Severity <= D3D12_MESSAGE_SEVERITY_ERROR;
                }
            }
            debug->ClearStoredMessages();
            if (error)
                throw Failure{E_FAIL, "validation error"};
        }
        if (!(submitted & 1))
            return true;
        auto *out = reinterpret_cast<ID3D11Texture2D *>(texture->nativeTexture().object);
        if (!out)
            throw Failure{E_FAIL, "lost QRhi texture"};
        verify(context->Wait(readFence.Get(), submitted), "consumer acquire");
        context->CopyResource(out, imported.Get());
        verify(context->Signal(readFence.Get(), submitted + 1), "consumer release");
        context->Flush();
        ++submitted;
        copiedToken = renderingToken;
        hasOutput = true;
        copiedAll = renderedAll;
        stats.dxrPresented = renderedRays && copiedAll;
        if (copiedAll)
            ++stats.completeCopies;
        ++stats.copies;
        return false;
    }
    void resize(QSize size) {
        if (size == QSize(int(width), int(height)))
            return;
        width = UINT(size.width());
        height = UINT(size.height());
        imported.Reset();
        target.Reset();
        targets[Frame] = {};
        targets[Linear] = {};
        if (engine) {
            ID3D12Resource *color = nullptr;
            if (!engine->resize(engine->surface, width, height, &color, &engine->shared))
                throw Failure{E_FAIL, "Wicked surface resize"};
            target = color;
        }
        createOutput();
        createTarget(Frame, width, height);
        cached[2] = 0;
        hasOutput = false;
        copiedToken = 0;
        copiedAll = false;
    }
    void draw(QSize size, std::span<const MeshPtr> visible, const QMatrix4x4 &camera, std::span<const Draw> draws,
              const QImage *atlasImage, std::span<const float> data,
              const std::shared_ptr<const SeaExclusion> &sea, const QImage *skyImage, uint64_t token,
              std::span<const float> post, std::span<const Vertex> lines, std::span<const Vertex> fills,
              const QImage *mapTint) {
        if (compiling.valid()) {
            if (compiling.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                ++stats.busy;
                return;
            }
            compiling.get();
        }
        if (!ready()) {
            ++stats.busy;
            return;
        }
        resize(size);
        verify(allocator->Reset(), "reset allocator");
        verify(commands->Reset(allocator.Get(), nullptr), "reset list");
        ID3D12DescriptorHeap *heaps[] = {views.Get()};
        commands->SetDescriptorHeaps(1, heaps);
        streamLimit = UINT(FrameBytes);
        cursor = dynamicCursor = creations = 0;
        mipCursor = FirstMipView;
        Scene scene{};
        if (data.size() == scene.size())
            std::copy_n(data.begin(), scene.size(), scene.begin());
        else if (!data.empty())
            throw Failure{E_INVALIDARG, "scene constants"};
        const auto mvp = rhi->clipSpaceCorrMatrix() * camera;
        std::memcpy(scene.data(), mvp.constData(), 64);
        prepare(visible, draws, atlasImage, sea, skyImage, scene, mapTint);
        if (!post.empty() && post.size() != 24)
            throw Failure{E_INVALIDARG, "post constants"};
        const bool staging = sameFrame && (stats.pending || stats.frameDropped);
        if (staging && stats.frameDropped && rayScene && (stats.rayBytes || stats.rayPending || stats.raySkipped)) {
            // A budget fallback may last indefinitely. Do not pin the last
            // camera's BLAS and its mesh buffers while waiting for headroom.
            rayScene->clear();
            rayFrame = {};
            stats.rayBytes = stats.rayInstances = stats.rayTriangles = stats.rayPending = stats.raySkipped = 0;
        }
        std::array<float,24> effects{};
        const bool resolve = !staging && !post.empty() && (post[0] > 0 || post[3] > .5f);
        renderedRays = false;
        if (!staging) {
            scene[33] = post.size() == 24 && post[3] > .5f ? 1.f : 0.f;
            traceScene(scene, atlasImage);
            if (scene[128] > .5f) {
                shadows(scene, CloseCascade);
                shadows(scene, DistantCascade);
            }
            if (scene[126] > .5f && std::ranges::any_of(blended, [](const auto *it) { return it->hasWater(); })) {
                if (refreshEffect(2)) render(scene, true);
            } else
                scene[126] = 0;
            indirectLight(scene);
            render(scene, false, resolve, lines, fills);
            if (resolve) {
                std::copy_n(post.begin(), effects.size(), effects.begin());
                effects[4] = 1.f / width;
                effects[5] = 1.f / height;
                effects[6] = float(width) / height;
                effects[7] = useIrradiance ? 1.f : 0.f;
                if (!engine) postProcess(effects);
                else {
                    ++stats.drawCalls;
                    ++stats.postDraws;
                }
            }
        }
        verify(commands->Close(), "close draw");
        ID3D12CommandList *lists[] = {commands.Get()};
        if (!engine) queue->ExecuteCommandLists(1, lists);
        const bool composed = !engine || engine->render(engine->surface, commands.Get(),
                                                        resolve ? effects.data() : nullptr, antialias, staging);
        // Signal also on failed composition so destruction can safely wait
        // for already-submitted scene resources before returning to Qt.
        // Upload-only frames have no consumer. Signal the even reuse value
        // directly and invalidate the previous camera's presentation token.
        submitted += staging ? 2 : 1;
        const auto result = queue->Signal(fence.Get(), submitted);
        if (FAILED(result)) {
            submitted -= staging ? 2 : 1;
            throw Failure{result, "producer signal"};
        }
        if (!composed) throw Failure{E_FAIL, "Wicked render path"};
        ++stats.frames;
        if (renderedRays) ++stats.rayFrames;
        stats.spareBytes = spareBytes;
        stats.frameUploadBytes = cursor;
        stats.frameDynamicBytes = dynamicCursor;
        stats.uploadBytes += cursor;
        stats.dropped += stats.frameDropped;
        renderingToken = token;
        renderedAll = !stats.frameDropped && !stats.pending && stats.visibleMeshes == stats.drawnMeshes &&
                      stats.effectMeshes == stats.drawnEffectMeshes;
        // Queue a GPU-side wait and a copy on the Qt immediate context before
        // it draws the viewport. Never present the preceding camera pose.
        if (staging) {
            copiedAll = stats.dxrPresented = false;
            copiedToken = 0;
        } else if (sameFrame) ready(true);
    }
};

Dx12Interop::Dx12Interop(QSize size) : size(size) {
    const auto mode = qEnvironmentVariableIntValue("WB_DX12_INTEROP");
    configure(mode == 1 || mode == 2, mode == 2, qEnvironmentVariableIntValue("WB_DX12_RAYTRACING") == 1, false);
}
void Dx12Interop::configure(bool enable, bool wicked, bool dxr, bool immediate) {
    d.reset();
    enabled = enable;
    useWicked = wicked;
    wantRays = dxr;
    sameFrame = immediate;
}
Dx12Interop::~Dx12Interop() = default;
bool Dx12Interop::setOutputSize(QSize pixels) {
    if (pixels.isEmpty() || pixels.width() > 4096 || pixels.height() > 4096 ||
        uint64_t(pixels.width()) * pixels.height() > 9 * MiB)
        return false;
    size = pixels;
    return true;
}
bool Dx12Interop::available() const {
    return enabled && d != nullptr;
}
Dx12Interop::Stats Dx12Interop::stats() const {
    return d ? d->stats : Stats{};
}
QRhiTexture *Dx12Interop::output() const {
    return available() && d->hasOutput && d->texture->pixelSize() == size ? d->texture.get() : nullptr;
}
bool Dx12Interop::outputComplete() const {
    return output() && d->copiedAll;
}
uint64_t Dx12Interop::outputToken() const {
    return output() ? d->copiedToken : 0;
}
void Dx12Interop::poll() {
    if (!available())
        return;
    try {
        d->ready();
    } catch (const Failure &e) {
        enabled = false;
        qWarning() << "DX12 interop disabled" << e.op << Qt::hex << unsigned(e.hr);
    } catch (const std::bad_alloc &) {
        enabled = false;
        qWarning() << "DX12 validation disabled after allocation failure";
    }
}
void Dx12Interop::probe(QRhi *rhi, std::span<const MeshPtr> visible, const QMatrix4x4 &viewProjection,
                        std::span<const Draw> draws, const QImage *atlas, std::span<const float> scene,
                        std::shared_ptr<const SeaExclusion> seaMask, const QImage *sky, uint64_t token,
                        std::span<const float> post, std::span<const Vertex> lines, std::span<const Vertex> fills,
                        const QImage *mapTint) {
    if (!enabled || !rhi || rhi->backend() != QRhi::D3D11)
        return;
    try {
        if (!d) {
            d = std::make_unique<Impl>(rhi, size, useWicked, wantRays, sameFrame);
            d->initialize();
        }
        if (rhi != d->rhi)
            throw Failure{E_FAIL, "device changed"};
        d->antialias = antialias;
        d->versions = versions;
        d->draw(size, visible, viewProjection, draws, atlas, scene, seaMask, sky, token, post, lines, fills, mapTint);
    } catch (const Failure &e) {
        enabled = false;
        qWarning() << "DX12 interop disabled" << e.op << Qt::hex << unsigned(e.hr);
    } catch (const std::bad_alloc &) {
        enabled = false;
        qWarning() << "DX12 interop disabled after allocation failure";
    } catch (const std::system_error &e) {
        enabled = false;
        qWarning() << "DX12 interop worker unavailable" << e.what();
    }
}
} // namespace wb
