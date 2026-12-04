#include "MemoryBudget.h"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <dxgi1_4.h>
#include <windows.h>
#include <wrl/client.h>
#else
#include <unistd.h>
#endif
namespace wb {
uint64_t physicalMemoryBytes() {
#ifdef _WIN32
    MEMORYSTATUSEX state{};
    state.dwLength = sizeof(state);
    return GlobalMemoryStatusEx(&state) ? state.ullTotalPhys : 0;
#else
    const auto pages = sysconf(_SC_PHYS_PAGES), pageSize = sysconf(_SC_PAGESIZE);
    return pages > 0 && pageSize > 0 ? uint64_t(pages) * uint64_t(pageSize) : 0;
#endif
}
uint64_t graphicsMemoryBudget(void *device) {
#ifdef _WIN32
    if (device) {
        using Microsoft::WRL::ComPtr;
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        if (SUCCEEDED(static_cast<ID3D11Device *>(device)->QueryInterface(IID_PPV_ARGS(&dxgi))) &&
            SUCCEEDED(dxgi->GetAdapter(&adapter))) {
            ComPtr<IDXGIAdapter3> modern;
            DXGI_QUERY_VIDEO_MEMORY_INFO memory{};
            if (SUCCEEDED(adapter.As(&modern)) &&
                SUCCEEDED(modern->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &memory)) &&
                memory.Budget)
                return memory.Budget / 2; // Leave room for effects, textures and other applications.
            DXGI_ADAPTER_DESC description{};
            if (SUCCEEDED(adapter->GetDesc(&description))) {
                const uint64_t capacity = description.DedicatedVideoMemory ? description.DedicatedVideoMemory
                                                                           : description.SharedSystemMemory;
                if (capacity)
                    return capacity / 2;
            }
        }
    }
#endif
    return 1024ull * 1024 * 1024; // Unknown backend/device keeps the previous bounded fallback.
}

} // namespace wb
