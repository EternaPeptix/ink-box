/*
 * Committed resources with title-visible memory (ADR 0009).
 *
 * On the console the D3D12 runtime allocates a committed resource's memory through XMemAlloc
 * with AllocatorId eXALLOCAllocatorId_D3D (128) and ObjectType Resource (4) (authorized GDK
 * documentation, "Direct3D 12 XMemAlloc object types"). Titles hook XMemAlloc to place that
 * memory themselves, and some check afterwards how much of their own pool those requests used.
 *
 * Here the host committed resource holds the contents. The resource also gets the same
 * XMemAlloc request, and its GPU virtual address is the address that request returned, so title
 * hooks and title address checks see what they would see on the console. The page size the
 * console runtime requests is not documented: this layer asks for 2 MB pages for allocations of
 * at least 2 MB and 64 KB pages otherwise (measured against one title; logged per resource).
 */
#include "xbox_facade.h"

#include <cstdio>

extern "C" __declspec(dllimport) PVOID WINAPI XMemAlloc(SIZE_T size, ULONGLONG attributes);

namespace {

constexpr ULONGLONG kObjectTypeResource = 4;
constexpr ULONGLONG kAllocatorIdD3D = 128ull << 16;   // XALLOC_ATTRIBUTES.AllocatorId, bits 16-23
constexpr ULONGLONG kPageSize64K = 1ull << 14;        // XALLOC_ATTRIBUTES.PageSize, bits 14-15
constexpr ULONGLONG kPageSize2M = 2ull << 14;
constexpr UINT64 k2M = 2ull << 20;

HRESULT finish(ID3D12Device* device, HRESULT hr, REFIID riid, void** ppv, const char* method) {
    if (FAILED(hr) || !ppv || !*ppv) return hr;
    // *ppv is the host resource as `riid`; every ID3D12Resource* interface pointer is the object.
    auto* resource = static_cast<ID3D12Resource*>(*ppv);
    const D3D12_RESOURCE_DESC desc = resource->GetDesc();
    const D3D12_RESOURCE_ALLOCATION_INFO info = device->GetResourceAllocationInfo(0, 1, &desc);
    const UINT64 size = info.SizeInBytes ? info.SizeInBytes : desc.Width;
    const ULONGLONG attributes = kObjectTypeResource | kAllocatorIdD3D | (size >= k2M ? kPageSize2M : kPageSize64K);
    void* title = XMemAlloc(static_cast<SIZE_T>(size), attributes);
    char detail[200];
    std::snprintf(detail, sizeof(detail), "%s dim=%d size=%llu page=%s title_va=%p", method,
                  static_cast<int>(desc.Dimension), static_cast<unsigned long long>(size),
                  size >= k2M ? "2MB" : "64KB", title);
    bx_log_emit(title ? BX_LOG_INFO : BX_LOG_WARN, "d3d12_xs", "committed_title_memory", detail);
    if (!title || !bx_xbox_title_memory_attach(resource, reinterpret_cast<uint64_t>(title), size, attributes)) {
        resource->Release();
        *ppv = nullptr;
        return E_OUTOFMEMORY;
    }
    return bx_xbox_wrap_result(hr, riid, ppv);
}

} // namespace

extern "C" {

HRESULT STDMETHODCALLTYPE bx_xbox_device_create_committed_resource(void* self, const D3D12_HEAP_PROPERTIES* heap,
                                                                   D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC* desc,
                                                                   D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear,
                                                                   REFIID riid, void** ppv) {
    BX_D3D_TRACE("XboxDevice", "CreateCommittedResource");
    auto* device = bx_xbox_host<ID3D12Device>(self);
    return finish(device, device->CreateCommittedResource(heap, flags, desc, state, clear, riid, ppv), riid, ppv,
                  "CreateCommittedResource");
}

HRESULT STDMETHODCALLTYPE bx_xbox_device_create_committed_resource1(void* self, const D3D12_HEAP_PROPERTIES* heap,
                                                                    D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC* desc,
                                                                    D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear,
                                                                    ID3D12ProtectedResourceSession* session, REFIID riid,
                                                                    void** ppv) {
    BX_D3D_TRACE("XboxDevice", "CreateCommittedResource1");
    auto* device = bx_xbox_host<ID3D12Device4>(self);
    return finish(device, device->CreateCommittedResource1(heap, flags, desc, state, clear, bx_xbox_unwrap_as(session), riid, ppv),
                  riid, ppv, "CreateCommittedResource1");
}

HRESULT STDMETHODCALLTYPE bx_xbox_device_create_committed_resource2(void* self, const D3D12_HEAP_PROPERTIES* heap,
                                                                    D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC1* desc,
                                                                    D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear,
                                                                    ID3D12ProtectedResourceSession* session, REFIID riid,
                                                                    void** ppv) {
    BX_D3D_TRACE("XboxDevice", "CreateCommittedResource2");
    auto* device = bx_xbox_host<ID3D12Device8>(self);
    return finish(device, device->CreateCommittedResource2(heap, flags, desc, state, clear, bx_xbox_unwrap_as(session), riid, ppv),
                  riid, ppv, "CreateCommittedResource2");
}

HRESULT STDMETHODCALLTYPE bx_xbox_device_create_committed_resource3(void* self, const D3D12_HEAP_PROPERTIES* heap,
                                                                    D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC1* desc,
                                                                    D3D12_BARRIER_LAYOUT layout, const D3D12_CLEAR_VALUE* clear,
                                                                    ID3D12ProtectedResourceSession* session, UINT32 formats,
                                                                    DXGI_FORMAT* castable, REFIID riid, void** ppv) {
    BX_D3D_TRACE("XboxDevice", "CreateCommittedResource3");
    auto* device = bx_xbox_host<ID3D12Device10>(self);
    return finish(device,
                  device->CreateCommittedResource3(heap, flags, desc, layout, clear, bx_xbox_unwrap_as(session), formats,
                                                   castable, riid, ppv),
                  riid, ppv, "CreateCommittedResource3");
}

} // extern "C"
