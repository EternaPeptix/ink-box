/*
 * Pipeline states on the Xbox-layout device (ADR 0009), and the opt-in null-render mode.
 *
 * Every pipeline creation goes through the M2 shader format gate (shader_gate.h, ADR 0008), so
 * each stage writes a `shader_gate` record, and the title's root signature is unwrapped before
 * the description reaches the host. The Xbox *X variants take extended descriptions
 * (D3D12XBOX_EXTENDED_*_PIPELINE_STATE_DESC) that have no host equivalent; their count is logged
 * and the base description is created.
 *
 * Null-render mode (BX_NULL_RENDER=1, off by default): a pipeline the host refuses, for example
 * one whose shaders are console-only, becomes a BetterXen null pipeline instead of a failure.
 * Binding it is recorded per command list, and draws and dispatches recorded while it is bound
 * are skipped. Everything else still runs, so fences complete and frames present, with the
 * skipped work missing from them. Each refusal and each skip is logged: the mode exists to see
 * how far a title gets, not to hide what it cannot run.
 */
#include "xbox_facade.h"

#include "proxy.h"
#include "shader_gate.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <vector>
#include <mutex>

namespace {

bool null_render_enabled() {
    static const bool enabled = [] {
        char value[8] = {};
        const DWORD n = GetEnvironmentVariableA("BX_NULL_RENDER", value, sizeof(value));
        const bool on = n > 0 && n < sizeof(value) && value[0] == '1';
        if (on) bx_log_emit(BX_LOG_WARN, "d3d12_xs", "null_render", "enabled: refused pipelines become null pipelines");
        return on;
    }();
    return enabled;
}

/* A pipeline-state object with no host pipeline behind it. */
class NullPipelineState final : public ID3D12PipelineState {
public:
    explicit NullPipelineState(ID3D12Device* device) : device_(device) { device_->AddRef(); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(ID3D12Object) || riid == __uuidof(ID3D12DeviceChild) ||
            riid == __uuidof(ID3D12Pageable) || riid == __uuidof(ID3D12PipelineState)) {
            *ppv = static_cast<ID3D12PipelineState*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs_;
        if (!left) {
            device_->Release();
            delete this;
        }
        return left;
    }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT* size, void*) override {
        if (size) *size = 0;
        return DXGI_ERROR_NOT_FOUND;
    }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetName(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID riid, void** ppv) override { return device_->QueryInterface(riid, ppv); }
    HRESULT STDMETHODCALLTYPE GetCachedBlob(ID3DBlob** blob) override {
        if (blob) *blob = nullptr;
        return E_NOTIMPL;
    }

private:
    ID3D12Device* device_;
    std::atomic<ULONG> refs_{1};
};

std::mutex g_lock;
NullPipelineState** g_nulls = nullptr;   // live null pipelines, so they can be recognised
size_t g_null_count = 0;
size_t g_null_capacity = 0;
ID3D12GraphicsCommandList** g_lists = nullptr;   // lists whose bound pipeline is a null pipeline
size_t g_list_count = 0;
size_t g_list_capacity = 0;

template <typename T>
bool push(T**& items, size_t& count, size_t& capacity, T* item) {
    if (count == capacity) {
        const size_t grown_capacity = capacity ? capacity * 2 : 16;
        auto** grown = new (std::nothrow) T*[grown_capacity];
        if (!grown) return false;
        for (size_t i = 0; i < count; ++i) grown[i] = items[i];
        delete[] items;
        items = grown;
        capacity = grown_capacity;
    }
    items[count++] = item;
    return true;
}

template <typename T>
bool erase(T** items, size_t& count, const T* item) {
    for (size_t i = 0; i < count; ++i) {
        if (items[i] == item) {
            items[i] = items[--count];
            return true;
        }
    }
    return false;
}

template <typename T>
bool contains(T* const* items, size_t count, const T* item) {
    for (size_t i = 0; i < count; ++i) {
        if (items[i] == item) return true;
    }
    return false;
}

/* Returns the host pipeline for a title pipeline, or nullptr for a null pipeline. */
ID3D12PipelineState* host_pipeline(ID3D12PipelineState* title, bool* is_null) {
    ID3D12PipelineState* host = bx_xbox_unwrap_as(title);
    std::lock_guard<std::mutex> guard(g_lock);
    *is_null = host && contains(g_nulls, g_null_count, static_cast<NullPipelineState*>(static_cast<void*>(host)));
    return *is_null ? nullptr : host;
}

void set_list_null(ID3D12GraphicsCommandList* list, bool null_bound) {
    std::lock_guard<std::mutex> guard(g_lock);
    const bool present = contains(g_lists, g_list_count, list);
    if (null_bound && !present) push(g_lists, g_list_count, g_list_capacity, list);
    if (!null_bound && present) erase(g_lists, g_list_count, list);
}

bool list_skips(ID3D12GraphicsCommandList* list, const char* what) {
    {
        std::lock_guard<std::mutex> guard(g_lock);
        if (!contains(g_lists, g_list_count, list)) return false;
    }
    static std::atomic<uint64_t> skipped{0};
    const uint64_t n = ++skipped;
    if ((n & (n - 1)) == 0) {   // 1, 2, 4, 8, ...: enough to follow without flooding the log
        char detail[96];
        std::snprintf(detail, sizeof(detail), "%s with a null pipeline bound; total skipped=%llu", what,
                      static_cast<unsigned long long>(n));
        bx_log_emit(BX_LOG_WARN, "d3d12_xs", "null_render_skip", detail);
    }
    return true;
}

HRESULT refused(ID3D12Device* device, HRESULT hr, const char* kind, REFIID riid, void** ppv) {
    char detail[128];
    std::snprintf(detail, sizeof(detail), "%s pipeline refused hr=0x%08lx%s", kind, static_cast<unsigned long>(hr),
                  null_render_enabled() ? "; null pipeline returned" : "");
    bx_log_emit(BX_LOG_WARN, "d3d12_xs", "pipeline_refused", detail);
    if (!null_render_enabled() || !ppv) return hr;
    auto* null_pso = new (std::nothrow) NullPipelineState(device);
    if (!null_pso) return E_OUTOFMEMORY;
    {
        std::lock_guard<std::mutex> guard(g_lock);
        if (!push(g_nulls, g_null_count, g_null_capacity, null_pso)) {
            null_pso->Release();
            return E_OUTOFMEMORY;
        }
    }
    *ppv = static_cast<ID3D12PipelineState*>(null_pso);
    return bx_xbox_wrap_result(S_OK, riid, ppv);
}

void log_extended(const char* kind, UINT count) {
    if (!count) return;
    char detail[96];
    std::snprintf(detail, sizeof(detail), "%s: %u extended description(s) not applied", kind, count);
    bx_log_emit(BX_LOG_WARN, "d3d12_xs", "pipeline_extended_desc", detail);
}

HRESULT create_compute(void* self, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID riid, void** ppv) {
    if (!desc || !ppv) return E_INVALIDARG;
    *ppv = nullptr;
    auto* device = bx_xbox_host<ID3D12Device>(self);
    BxShaderGate gate;
    D3D12_COMPUTE_PIPELINE_STATE_DESC admitted = *desc;
    admitted.pRootSignature = bx_xbox_unwrap_as(desc->pRootSignature);
    HRESULT hr = gate.admit("compute", "CS", desc->CS, admitted.CS);
    if (SUCCEEDED(hr)) hr = device->CreateComputePipelineState(&admitted, riid, ppv);
    if (FAILED(hr)) return refused(device, hr, "compute", riid, ppv);
    return bx_xbox_wrap_result(hr, riid, ppv);
}

HRESULT create_graphics(void* self, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID riid, void** ppv) {
    if (!desc || !ppv) return E_INVALIDARG;
    *ppv = nullptr;
    auto* device = bx_xbox_host<ID3D12Device>(self);
    BxShaderGate gate;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC admitted = *desc;
    admitted.pRootSignature = bx_xbox_unwrap_as(desc->pRootSignature);
    HRESULT hr = gate.admit("graphics", "VS", desc->VS, admitted.VS);
    if (SUCCEEDED(hr)) hr = gate.admit("graphics", "PS", desc->PS, admitted.PS);
    if (SUCCEEDED(hr)) hr = gate.admit("graphics", "DS", desc->DS, admitted.DS);
    if (SUCCEEDED(hr)) hr = gate.admit("graphics", "HS", desc->HS, admitted.HS);
    if (SUCCEEDED(hr)) hr = gate.admit("graphics", "GS", desc->GS, admitted.GS);
    if (SUCCEEDED(hr)) hr = device->CreateGraphicsPipelineState(&admitted, riid, ppv);
    if (FAILED(hr)) return refused(device, hr, "graphics", riid, ppv);
    return bx_xbox_wrap_result(hr, riid, ppv);
}

HRESULT create_stream(void* self, const D3D12_PIPELINE_STATE_STREAM_DESC* desc, REFIID riid, void** ppv) {
    if (!desc || !ppv) return E_INVALIDARG;
    *ppv = nullptr;
    auto* device = bx_xbox_host<ID3D12Device2>(self);
    std::vector<uint8_t> stream;
    std::vector<size_t> offsets;
    std::vector<const char*> names;
    size_t root_offset = SIZE_MAX;
    HRESULT hr = copy_stream(*desc, stream, offsets, names, &root_offset);
    if (FAILED(hr)) {
        char detail[96];
        std::snprintf(detail, sizeof(detail), "stream of %llu bytes not parsed (unknown or console subobject?)",
                      static_cast<unsigned long long>(desc->SizeInBytes));
        bx_log_emit(BX_LOG_WARN, "d3d12_xs", "pso_stream", detail);
        return refused(device, hr, "stream", riid, ppv);
    }
    if (root_offset != SIZE_MAX) {
        ID3D12RootSignature* root = nullptr;
        std::memcpy(&root, &stream[root_offset], sizeof(root));
        root = bx_xbox_unwrap_as(root);
        std::memcpy(&stream[root_offset], &root, sizeof(root));
    }
    BxShaderGate gate;
    for (size_t i = 0; i < offsets.size() && SUCCEEDED(hr); ++i) {
        D3D12_SHADER_BYTECODE in{};
        std::memcpy(&in, &stream[offsets[i]], sizeof(in));
        D3D12_SHADER_BYTECODE out = in;
        hr = gate.admit("stream", names[i], in, out);
        if (SUCCEEDED(hr)) std::memcpy(&stream[offsets[i]], &out, sizeof(out));
    }
    D3D12_PIPELINE_STATE_STREAM_DESC admitted = *desc;
    admitted.pPipelineStateSubobjectStream = stream.data();
    if (SUCCEEDED(hr)) hr = device->CreatePipelineState(&admitted, riid, ppv);
    if (FAILED(hr)) return refused(device, hr, "stream", riid, ppv);
    return bx_xbox_wrap_result(hr, riid, ppv);
}

} // namespace

extern "C" HRESULT STDMETHODCALLTYPE bx_xbox_device_create_pipeline_state(void* self, const D3D12_PIPELINE_STATE_STREAM_DESC* desc,
                                                                         REFIID riid, void** ppv) {
    BX_D3D_TRACE("XboxDevice", "CreatePipelineState");
    return create_stream(self, desc, riid, ppv);
}

bool bx_xbox_pipeline_is_null(ID3D12PipelineState* title) {
    bool is_null = false;
    host_pipeline(title, &is_null);
    return is_null;
}

void bx_xbox_pipeline_forget(IUnknown* host) {
    std::lock_guard<std::mutex> guard(g_lock);
    erase(g_nulls, g_null_count, static_cast<NullPipelineState*>(static_cast<void*>(host)));
}

void bx_xbox_list_forget(IUnknown* host) {
    std::lock_guard<std::mutex> guard(g_lock);
    erase(g_lists, g_list_count, static_cast<ID3D12GraphicsCommandList*>(static_cast<void*>(host)));
}

extern "C" {

HRESULT STDMETHODCALLTYPE bx_xbox_device_create_compute_pipeline_state(void* self, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc,
                                                                       REFIID riid, void** ppv) {
    BX_D3D_TRACE("XboxDevice", "CreateComputePipelineState");
    return create_compute(self, desc, riid, ppv);
}

HRESULT STDMETHODCALLTYPE bx_xbox_device_create_graphics_pipeline_state(void* self, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc,
                                                                        REFIID riid, void** ppv) {
    BX_D3D_TRACE("XboxDevice", "CreateGraphicsPipelineState");
    return create_graphics(self, desc, riid, ppv);
}

HRESULT STDMETHODCALLTYPE bx_xbox_device_create_compute_pipeline_state_x(void* self, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc,
                                                                         UINT extended_count, const void*, REFIID riid,
                                                                         void** ppv) {
    BX_D3D_TRACE("XboxDevice", "CreateComputePipelineStateX");
    log_extended("CreateComputePipelineStateX", extended_count);
    return create_compute(self, desc, riid, ppv);
}

HRESULT STDMETHODCALLTYPE bx_xbox_device_create_graphics_pipeline_state_x(void* self, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc,
                                                                          UINT extended_count, const void*, REFIID riid,
                                                                          void** ppv) {
    BX_D3D_TRACE("XboxDevice", "CreateGraphicsPipelineStateX");
    log_extended("CreateGraphicsPipelineStateX", extended_count);
    return create_graphics(self, desc, riid, ppv);
}

void STDMETHODCALLTYPE bx_xbox_list_set_pipeline_state(void* self, ID3D12PipelineState* pso) {
    BX_D3D_TRACE("XboxGraphicsCommandList", "SetPipelineState");
    auto* list = bx_xbox_host<ID3D12GraphicsCommandList>(self);
    bool is_null = false;
    ID3D12PipelineState* host = host_pipeline(pso, &is_null);
    set_list_null(list, is_null);
    if (!is_null) list->SetPipelineState(host);
}

HRESULT STDMETHODCALLTYPE bx_xbox_list_reset(void* self, ID3D12CommandAllocator* allocator, ID3D12PipelineState* pso) {
    BX_D3D_TRACE("XboxGraphicsCommandList", "Reset");
    auto* list = bx_xbox_host<ID3D12GraphicsCommandList>(self);
    bool is_null = false;
    ID3D12PipelineState* host = host_pipeline(pso, &is_null);
    set_list_null(list, is_null);
    bx_xbox_gpu_writes_reset(list);
    return list->Reset(bx_xbox_unwrap_as(allocator), host);
}

void STDMETHODCALLTYPE bx_xbox_list_draw_instanced(void* self, UINT vertices, UINT instances, UINT first_vertex,
                                                   UINT first_instance) {
    BX_D3D_TRACE("XboxGraphicsCommandList", "DrawInstanced");
    auto* list = bx_xbox_host<ID3D12GraphicsCommandList>(self);
    if (!list_skips(list, "DrawInstanced")) list->DrawInstanced(vertices, instances, first_vertex, first_instance);
}

void STDMETHODCALLTYPE bx_xbox_list_draw_indexed_instanced(void* self, UINT indices, UINT instances, UINT first_index,
                                                           INT base_vertex, UINT first_instance) {
    BX_D3D_TRACE("XboxGraphicsCommandList", "DrawIndexedInstanced");
    auto* list = bx_xbox_host<ID3D12GraphicsCommandList>(self);
    if (!list_skips(list, "DrawIndexedInstanced")) {
        list->DrawIndexedInstanced(indices, instances, first_index, base_vertex, first_instance);
    }
}

void STDMETHODCALLTYPE bx_xbox_list_dispatch(void* self, UINT x, UINT y, UINT z) {
    BX_D3D_TRACE("XboxGraphicsCommandList", "Dispatch");
    auto* list = bx_xbox_host<ID3D12GraphicsCommandList>(self);
    if (!list_skips(list, "Dispatch")) list->Dispatch(x, y, z);
}

void STDMETHODCALLTYPE bx_xbox_list_execute_indirect(void* self, ID3D12CommandSignature* signature, UINT max_commands,
                                                     ID3D12Resource* arguments, UINT64 arguments_offset,
                                                     ID3D12Resource* count, UINT64 count_offset) {
    BX_D3D_TRACE("XboxGraphicsCommandList", "ExecuteIndirect");
    auto* list = bx_xbox_host<ID3D12GraphicsCommandList>(self);
    if (list_skips(list, "ExecuteIndirect")) return;
    list->ExecuteIndirect(bx_xbox_unwrap_as(signature), max_commands, bx_xbox_unwrap_as(arguments), arguments_offset,
                          bx_xbox_unwrap_as(count), count_offset);
}

} // extern "C"

extern "C" HRESULT STDMETHODCALLTYPE bx_xbox_device_create_command_signature(void* self, const D3D12_COMMAND_SIGNATURE_DESC* desc,
                                                                            ID3D12RootSignature* root, REFIID riid, void** ppv) {
    BX_D3D_TRACE("XboxDevice", "CreateCommandSignature");
    if (!desc || !ppv) return E_INVALIDARG;
    *ppv = nullptr;
    // D3D12XBOX_INDIRECT_ARGUMENT_TYPE_* values start at 100 and have no PC equivalent, except
    // DISPATCH_SINGLE / DISPATCH_L2 (105): a dispatch whose arguments are D3D12_DISPATCH_ARGUMENTS
    // and whose D3D12XBOX_DISPATCH_FLAGS are a direct parameter (authorized GDK documentation), so
    // the host gets D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH. The flags are cache hints and are dropped.
    constexpr int kFirstXboxArgument = 100;
    constexpr int kXboxDispatchSingle = 105;
    constexpr UINT kMaxArguments = 32;
    D3D12_INDIRECT_ARGUMENT_DESC host_args[kMaxArguments] = {};
    char types[160] = {};
    size_t used = 0;
    bool console_only = desc->NumArgumentDescs > kMaxArguments;
    for (UINT i = 0; i < desc->NumArgumentDescs && i < kMaxArguments && desc->pArgumentDescs; ++i) {
        const int type = static_cast<int>(desc->pArgumentDescs[i].Type);
        host_args[i] = desc->pArgumentDescs[i];
        if (type == kXboxDispatchSingle) {
            host_args[i] = {};
            host_args[i].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
        } else if (type >= kFirstXboxArgument) {
            console_only = true;
        }
        if (used < sizeof(types) - 8) used += std::snprintf(types + used, sizeof(types) - used, "%s%d", i ? "," : "", type);
    }
    D3D12_COMMAND_SIGNATURE_DESC host_desc = *desc;
    host_desc.pArgumentDescs = host_args;
    auto* device = bx_xbox_host<ID3D12Device>(self);
    HRESULT hr = console_only ? E_NOTIMPL
                              : device->CreateCommandSignature(&host_desc, bx_xbox_unwrap_as(root), riid, ppv);
    char detail[256];
    std::snprintf(detail, sizeof(detail), "stride=%u args=[%s] root_signature=%d hr=0x%08lx%s", desc->ByteStride, types,
                  root ? 1 : 0, static_cast<unsigned long>(hr), console_only ? " (console argument types)" : "");
    bx_log_emit(FAILED(hr) ? BX_LOG_WARN : BX_LOG_INFO, "d3d12_xs", "command_signature", detail);
    return SUCCEEDED(hr) ? bx_xbox_wrap_result(hr, riid, ppv) : hr;
}

namespace {
void log_once(std::atomic<bool>& flag, const char* event, const char* detail) {
    if (!flag.exchange(true)) bx_log_emit(BX_LOG_INFO, "d3d12_xs", event, detail);
}
} // namespace

extern "C" {

HRESULT STDMETHODCALLTYPE bx_xbox_list_reset_x(void* self, ID3D12CommandAllocator* allocator, ID3D12PipelineState* pso,
                                                UINT flags) {
    BX_D3D_TRACE("XboxGraphicsCommandList", "ResetX");
    static std::atomic<bool> logged{false};
    if (flags) log_once(logged, "reset_x_flags", "D3D12XBOX_COMMAND_LIST_RESET_FLAGS have no host meaning; ignored");
    return bx_xbox_list_reset(self, allocator, pso);
}

// Console cache synchronisation points. The closest host D3D12 operation is a global UAV
// barrier: all prior UAV work completes before later work starts.
void STDMETHODCALLTYPE bx_xbox_list_sync_x(void* self, UINT, UINT, D3D12_GPU_VIRTUAL_ADDRESS, SIZE_T) {
    BX_D3D_TRACE("XboxGraphicsCommandList", "SyncTopOfPipeX/SyncBottomOfPipeX");
    static std::atomic<bool> logged{false};
    log_once(logged, "sync_x", "SyncTopOfPipeX/SyncBottomOfPipeX recorded as a global UAV barrier");
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    bx_xbox_host<ID3D12GraphicsCommandList>(self)->ResourceBarrier(1, &barrier);
}

void STDMETHODCALLTYPE bx_xbox_allocator_set_callback_x(void*, void* callback, UINT64) {
    BX_D3D_TRACE("XboxCommandAllocator", "SetAllocatorCallbackX");
    static std::atomic<bool> logged{false};
    if (callback) {
        log_once(logged, "allocator_callback_x",
                 "SetAllocatorCallbackX accepted; host command lists do not allocate from title memory, so it is never called");
    }
}

} // extern "C"

/*
 * DeserializeGraphics/ComputePipelineStateX create a pipeline from a serialized console pipeline
 * (console shader code), which has no host form. They fail with E_NOTIMPL (logged as a refused
 * pipeline); in null-render mode they return a null pipeline like any other refused pipeline.
 */
extern "C" HRESULT STDMETHODCALLTYPE bx_xbox_device_deserialize_graphics_pipeline_state_x(void* self, const void*, REFIID riid,
                                                                                         void** ppv) {
    BX_D3D_TRACE("XboxDevice", "DeserializeGraphicsPipelineStateX");
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    return refused(bx_xbox_host<ID3D12Device>(self), E_NOTIMPL, "deserialized graphics (console code)", riid, ppv);
}

extern "C" HRESULT STDMETHODCALLTYPE bx_xbox_device_deserialize_compute_pipeline_state_x(void* self, const void*, REFIID riid,
                                                                                        void** ppv) {
    BX_D3D_TRACE("XboxDevice", "DeserializeComputePipelineStateX");
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    return refused(bx_xbox_host<ID3D12Device>(self), E_NOTIMPL, "deserialized compute (console code)", riid, ppv);
}

/*
 * CreateDerived{Graphics,Compute}PipelineStateX: a pipeline equal to `source` with some state
 * groups replaced. Derived from a null pipeline, the result is a null pipeline too. Deriving
 * from a host pipeline needs its creation description, which this layer does not keep yet: that
 * case is refused (logged) and, in null-render mode, is a null pipeline as well.
 */
namespace {
HRESULT derived(void* self, ID3D12PipelineState* source, REFIID riid, void** ppv, const char* kind) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    const bool from_null = bx_xbox_pipeline_is_null(source);
    if (!from_null) {
        static std::atomic<int> logged{0};
        if (logged.fetch_add(1) < 4) {
            bx_log_emit(BX_LOG_WARN, "d3d12_xs", "pipeline_derived",
                        "deriving from a host pipeline is not implemented (its creation description is not kept)");
        }
    }
    return refused(bx_xbox_host<ID3D12Device>(self), E_NOTIMPL, kind, riid, ppv);
}
} // namespace

extern "C" HRESULT STDMETHODCALLTYPE bx_xbox_device_create_derived_graphics_pipeline_state_x(void* self, ID3D12PipelineState* source,
                                                                                            UINT, const void*, REFIID riid, void** ppv) {
    BX_D3D_TRACE("XboxDevice", "CreateDerivedGraphicsPipelineStateX");
    return derived(self, source, riid, ppv, "derived graphics");
}

extern "C" HRESULT STDMETHODCALLTYPE bx_xbox_device_create_derived_compute_pipeline_state_x(void* self, ID3D12PipelineState* source,
                                                                                           UINT, const void*, REFIID riid, void** ppv) {
    BX_D3D_TRACE("XboxDevice", "CreateDerivedComputePipelineStateX");
    return derived(self, source, riid, ppv, "derived compute");
}
