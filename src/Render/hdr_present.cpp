#include "src/Render/hdr_present.h"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <atomic>
#include <cwchar>
#include <iterator>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>

#include "src/Render/hdr_model.h"
#include "src/Render/shaders/hdr_shaders.gen.h"
#include "src/Render/shaders/present_shaders.gen.h"
#include "src/settings.h"

namespace band3::render::hdr {
namespace {

using Microsoft::WRL::ComPtr;

constexpr DXGI_FORMAT kOutputFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

std::atomic<bool> g_showing{false};

ComPtr<IDXGIFactory1> NewFactory() {
    using Create = HRESULT(WINAPI*)(REFIID, void**);
    static const auto create = [] {
        HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
        return dxgi ? reinterpret_cast<Create>(GetProcAddress(dxgi, "CreateDXGIFactory1"))
                    : nullptr;
    }();
    ComPtr<IDXGIFactory1> factory;
    if (create) create(IID_PPV_ARGS(&factory));
    return factory;
}

// Windows' SDR content brightness on the display named `device`, 0 if unknown
float SdrWhiteNits(const wchar_t* device) {
    UINT32 path_count = 0, mode_count = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) !=
        ERROR_SUCCESS)
        return 0;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count,
                           modes.data(), nullptr) != ERROR_SUCCESS)
        return 0;
    paths.resize(path_count);
    for (const DISPLAYCONFIG_PATH_INFO& path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source),
                         path.sourceInfo.adapterId, path.sourceInfo.id};
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS ||
            std::wcscmp(source.viewGdiDeviceName, device) != 0)
            continue;
        DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
        white.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, sizeof(white),
                        path.targetInfo.adapterId, path.targetInfo.id};
        if (DisplayConfigGetDeviceInfo(&white.header) != ERROR_SUCCESS) return 0;
        // in thousandths of 80 nits
        return float(white.SDRWhiteLevel) / 1000.0f * kScRgbNits;
    }
    return 0;
}

Display ReadDisplay(IDXGIFactory1* factory, HMONITOR monitor) {
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; SUCCEEDED(factory->EnumAdapters1(a, &adapter)); a++) {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; SUCCEEDED(adapter->EnumOutputs(o, &output)); o++) {
            ComPtr<IDXGIOutput6> output6;
            DXGI_OUTPUT_DESC1 desc{};
            if (FAILED(output.As(&output6)) || FAILED(output6->GetDesc1(&desc)) ||
                desc.Monitor != monitor)
                continue;
            Display d;
            d.hdr = desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
            d.peak = desc.MaxLuminance;
            d.sdr_white = SdrWhiteNits(desc.DeviceName);
            return d;
        }
    }
    return {};
}

// What the presenter gets as its swap chain. It draws on one thread at a time
// and waits for its own work, so only this class's is waited for here.
class HdrSwapChain final : public IDXGISwapChain3 {
 public:
    // null if anything couldn't be made (logged)
    static ComPtr<HdrSwapChain> Create(ID3D12Device* device, ID3D12CommandQueue* queue, HWND hwnd,
                                       ComPtr<IDXGISwapChain3> real, DXGI_FORMAT format) {
        ComPtr<HdrSwapChain> s;
        s.Attach(new HdrSwapChain(device, queue, hwnd, std::move(real), format));
        const HRESULT hr = s->Init();
        if (SUCCEEDED(hr)) return s;
        REXLOG_WARN("native_hdr: couldn't set up its output ({:#x})", uint32_t(hr));
        return nullptr;
    }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDXGIObject) ||
            iid == __uuidof(IDXGIDeviceSubObject) || iid == __uuidof(IDXGISwapChain) ||
            iid == __uuidof(IDXGISwapChain1) || iid == __uuidof(IDXGISwapChain2) ||
            iid == __uuidof(IDXGISwapChain3)) {
            *out = static_cast<IDXGISwapChain3*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs_;
        if (!left) delete this;
        return left;
    }

    // IDXGISwapChain: what's done differently
    HRESULT STDMETHODCALLTYPE GetBuffer(UINT i, REFIID iid, void** out) override {
        if (i >= buffers_.size()) return DXGI_ERROR_INVALID_CALL;
        return buffers_[i].drawn->QueryInterface(iid, out);
    }
    HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT count, UINT w, UINT h, DXGI_FORMAT format,
                                            UINT flags) override {
        if ((count && count != buffers_.size()) ||
            (format != DXGI_FORMAT_UNKNOWN && format != format_))
            return DXGI_ERROR_INVALID_CALL;
        WaitForAll();
        for (Buffer& b : buffers_) {
            b.drawn.Reset();
            b.shown.Reset();
        }
        const HRESULT hr = real_->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, flags);
        return FAILED(hr) ? hr : MakeBuffers();
    }
    HRESULT STDMETHODCALLTYPE Present(UINT interval, UINT flags) override {
        if (!(flags & DXGI_PRESENT_TEST)) {
            const HRESULT hr = Convert();
            if (FAILED(hr)) return hr;
        }
        return real_->Present(interval, flags);
    }
    HRESULT STDMETHODCALLTYPE Present1(UINT interval, UINT flags,
                                       const DXGI_PRESENT_PARAMETERS*) override {
        return Present(interval, flags);
    }
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC* desc) override {
        const HRESULT hr = real_->GetDesc(desc);
        if (SUCCEEDED(hr)) desc->BufferDesc.Format = format_;
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_SWAP_CHAIN_DESC1* desc) override {
        const HRESULT hr = real_->GetDesc1(desc);
        if (SUCCEEDED(hr)) desc->Format = format_;
        return hr;
    }
    // the 8-bit picture's is this class's to choose
    HRESULT STDMETHODCALLTYPE CheckColorSpaceSupport(DXGI_COLOR_SPACE_TYPE, UINT* support) override {
        if (!support) return E_POINTER;
        *support = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetColorSpace1(DXGI_COLOR_SPACE_TYPE) override {
        return DXGI_ERROR_INVALID_CALL;
    }
    HRESULT STDMETHODCALLTYPE ResizeBuffers1(UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*,
                                             IUnknown* const*) override {
        return DXGI_ERROR_INVALID_CALL;
    }

    // the rest are the real one's
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID n, UINT s, const void* d) override {
        return real_->SetPrivateData(n, s, d);
    }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID n, const IUnknown* d) override {
        return real_->SetPrivateDataInterface(n, d);
    }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID n, UINT* s, void* d) override {
        return real_->GetPrivateData(n, s, d);
    }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID iid, void** out) override {
        return real_->GetParent(iid, out);
    }
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID iid, void** out) override {
        return real_->GetDevice(iid, out);
    }
    HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL on, IDXGIOutput* target) override {
        return real_->SetFullscreenState(on, target);
    }
    HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL* on, IDXGIOutput** target) override {
        return real_->GetFullscreenState(on, target);
    }
    HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC* mode) override {
        return real_->ResizeTarget(mode);
    }
    HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput** out) override {
        return real_->GetContainingOutput(out);
    }
    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS* stats) override {
        return real_->GetFrameStatistics(stats);
    }
    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT* count) override {
        return real_->GetLastPresentCount(count);
    }
    HRESULT STDMETHODCALLTYPE GetFullscreenDesc(DXGI_SWAP_CHAIN_FULLSCREEN_DESC* desc) override {
        return real_->GetFullscreenDesc(desc);
    }
    HRESULT STDMETHODCALLTYPE GetHwnd(HWND* hwnd) override { return real_->GetHwnd(hwnd); }
    HRESULT STDMETHODCALLTYPE GetCoreWindow(REFIID iid, void** out) override {
        return real_->GetCoreWindow(iid, out);
    }
    BOOL STDMETHODCALLTYPE IsTemporaryMonoSupported() override {
        return real_->IsTemporaryMonoSupported();
    }
    HRESULT STDMETHODCALLTYPE GetRestrictToOutput(IDXGIOutput** out) override {
        return real_->GetRestrictToOutput(out);
    }
    HRESULT STDMETHODCALLTYPE SetBackgroundColor(const DXGI_RGBA* color) override {
        return real_->SetBackgroundColor(color);
    }
    HRESULT STDMETHODCALLTYPE GetBackgroundColor(DXGI_RGBA* color) override {
        return real_->GetBackgroundColor(color);
    }
    HRESULT STDMETHODCALLTYPE SetRotation(DXGI_MODE_ROTATION rotation) override {
        return real_->SetRotation(rotation);
    }
    HRESULT STDMETHODCALLTYPE GetRotation(DXGI_MODE_ROTATION* rotation) override {
        return real_->GetRotation(rotation);
    }
    HRESULT STDMETHODCALLTYPE SetSourceSize(UINT w, UINT h) override {
        return real_->SetSourceSize(w, h);
    }
    HRESULT STDMETHODCALLTYPE GetSourceSize(UINT* w, UINT* h) override {
        return real_->GetSourceSize(w, h);
    }
    HRESULT STDMETHODCALLTYPE SetMaximumFrameLatency(UINT latency) override {
        return real_->SetMaximumFrameLatency(latency);
    }
    HRESULT STDMETHODCALLTYPE GetMaximumFrameLatency(UINT* latency) override {
        return real_->GetMaximumFrameLatency(latency);
    }
    HANDLE STDMETHODCALLTYPE GetFrameLatencyWaitableObject() override {
        return real_->GetFrameLatencyWaitableObject();
    }
    HRESULT STDMETHODCALLTYPE SetMatrixTransform(const DXGI_MATRIX_3X2_F* m) override {
        return real_->SetMatrixTransform(m);
    }
    HRESULT STDMETHODCALLTYPE GetMatrixTransform(DXGI_MATRIX_3X2_F* m) override {
        return real_->GetMatrixTransform(m);
    }
    UINT STDMETHODCALLTYPE GetCurrentBackBufferIndex() override {
        return real_->GetCurrentBackBufferIndex();
    }

 private:
    struct Buffer {
        ComPtr<ID3D12Resource> drawn;  // the presenter's, 8-bit
        ComPtr<ID3D12Resource> shown;  // the real swap chain's
        ComPtr<ID3D12CommandAllocator> allocator;
        UINT64 submitted = 0;  // fence_'s value once its last Convert is done
    };

    HdrSwapChain(ID3D12Device* device, ID3D12CommandQueue* queue, HWND hwnd,
                 ComPtr<IDXGISwapChain3> real, DXGI_FORMAT format)
        : device_(device), queue_(queue), hwnd_(hwnd), real_(std::move(real)), format_(format) {}

    ~HdrSwapChain() {
        WaitForAll();
        if (fence_event_) CloseHandle(fence_event_);
        g_showing.store(false, std::memory_order_relaxed);
    }

    HRESULT Init() {
        HRESULT hr = real_->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709);
        if (FAILED(hr)) return hr;
        DXGI_SWAP_CHAIN_DESC1 desc{};
        if (FAILED(hr = real_->GetDesc1(&desc))) return hr;
        buffers_.resize(desc.BufferCount);

        // b0: HdrOutputConstants; t0: the drawn window
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.Num32BitValues = 3;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_DESCRIPTOR_RANGE range{};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = 1;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable = {1, &range};
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC root{};
        root.NumParameters = 2;
        root.pParameters = params;
        // d3d12.dll is loaded: the device came from it
        const auto serialize = reinterpret_cast<PFN_D3D12_SERIALIZE_ROOT_SIGNATURE>(
            GetProcAddress(GetModuleHandleW(L"d3d12.dll"), "D3D12SerializeRootSignature"));
        if (!serialize) return E_FAIL;
        ComPtr<ID3DBlob> blob;
        if (FAILED(hr = serialize(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr))) return hr;
        if (FAILED(hr = device_->CreateRootSignature(0, blob->GetBufferPointer(),
                                                     blob->GetBufferSize(), IID_PPV_ARGS(&root_))))
            return hr;

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = root_.Get();
        pd.VS = {shaders::kPresentVertexDxbc, sizeof(shaders::kPresentVertexDxbc)};
        pd.PS = {shaders::kHdrOutputPixelDxbc, sizeof(shaders::kHdrOutputPixelDxbc)};
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.RasterizerState.DepthClipEnable = TRUE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = kOutputFormat;
        pd.SampleDesc.Count = 1;
        if (FAILED(hr = device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pipeline_))))
            return hr;

        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.NumDescriptors = desc.BufferCount;
        heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        if (FAILED(hr = device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&rtvs_)))) return hr;
        heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FAILED(hr = device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&srvs_)))) return hr;

        for (Buffer& b : buffers_) {
            if (FAILED(hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                            IID_PPV_ARGS(&b.allocator))))
                return hr;
        }
        if (FAILED(hr = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                   buffers_[0].allocator.Get(), nullptr,
                                                   IID_PPV_ARGS(&list_))) ||
            FAILED(hr = list_->Close()) ||
            FAILED(hr = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_))))
            return hr;
        fence_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!fence_event_) return HRESULT_FROM_WIN32(GetLastError());
        if (FAILED(hr = MakeBuffers())) return hr;
        FollowDisplay();
        return S_OK;
    }

    HRESULT MakeBuffers() {
        const UINT rtv_step =
            device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        const UINT srv_step =
            device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        for (UINT i = 0; i < buffers_.size(); i++) {
            Buffer& b = buffers_[i];
            HRESULT hr = real_->GetBuffer(i, IID_PPV_ARGS(&b.shown));
            if (FAILED(hr)) return hr;
            D3D12_RESOURCE_DESC desc = b.shown->GetDesc();
            desc.Format = format_;
            desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            const D3D12_HEAP_PROPERTIES memory{D3D12_HEAP_TYPE_DEFAULT};
            // the presenter's clear
            const D3D12_CLEAR_VALUE clear{format_, {0.0f, 0.0f, 0.0f, 1.0f}};
            // a swap chain's buffers are handed over in PRESENT
            hr = device_->CreateCommittedResource(&memory, D3D12_HEAP_FLAG_NONE, &desc,
                                                  D3D12_RESOURCE_STATE_PRESENT, &clear,
                                                  IID_PPV_ARGS(&b.drawn));
            if (FAILED(hr)) return hr;
            D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvs_->GetCPUDescriptorHandleForHeapStart();
            rtv.ptr += SIZE_T(i) * rtv_step;
            device_->CreateRenderTargetView(b.shown.Get(), nullptr, rtv);
            D3D12_CPU_DESCRIPTOR_HANDLE srv = srvs_->GetCPUDescriptorHandleForHeapStart();
            srv.ptr += SIZE_T(i) * srv_step;
            device_->CreateShaderResourceView(b.drawn.Get(), nullptr, srv);
        }
        return S_OK;
    }

    // draws the presenter's buffer into the real one
    HRESULT Convert() {
        FollowDisplay();
        const Levels levels = LevelsFor(display_, REXCVAR_GET(native_hdr_white),
                                        REXCVAR_GET(native_hdr_peak));
        const UINT i = real_->GetCurrentBackBufferIndex();
        Buffer& b = buffers_[i];
        WaitFor(b.submitted);
        HRESULT hr;
        if (FAILED(hr = b.allocator->Reset()) ||
            FAILED(hr = list_->Reset(b.allocator.Get(), pipeline_.Get())))
            return hr;
        D3D12_RESOURCE_BARRIER barriers[2]{};
        for (D3D12_RESOURCE_BARRIER& r : barriers) {
            r.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            r.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            r.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        }
        barriers[0].Transition.pResource = b.drawn.Get();
        barriers[0].Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        barriers[1].Transition.pResource = b.shown.Get();
        barriers[1].Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        list_->ResourceBarrier(2, barriers);

        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvs_->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += SIZE_T(i) *
                   device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_GPU_DESCRIPTOR_HANDLE srv = srvs_->GetGPUDescriptorHandleForHeapStart();
        srv.ptr += UINT64(i) * device_->GetDescriptorHandleIncrementSize(
                                   D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        const D3D12_RESOURCE_DESC desc = b.shown->GetDesc();
        const D3D12_VIEWPORT viewport{0, 0, float(desc.Width), float(desc.Height), 0, 1};
        const D3D12_RECT scissor{0, 0, LONG(desc.Width), LONG(desc.Height)};
        ID3D12DescriptorHeap* const heap = srvs_.Get();
        list_->SetDescriptorHeaps(1, &heap);
        list_->SetGraphicsRootSignature(root_.Get());
        const struct {
            float paper, peak;
            UINT hdr;
        } constants{levels.paper, levels.peak, display_.hdr ? 1u : 0u};
        list_->SetGraphicsRoot32BitConstants(0, 3, &constants, 0);
        list_->SetGraphicsRootDescriptorTable(1, srv);
        list_->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        list_->RSSetViewports(1, &viewport);
        list_->RSSetScissorRects(1, &scissor);
        list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list_->DrawInstanced(3, 1, 0, 0);

        for (D3D12_RESOURCE_BARRIER& r : barriers)
            std::swap(r.Transition.StateBefore, r.Transition.StateAfter);
        list_->ResourceBarrier(2, barriers);
        if (FAILED(hr = list_->Close())) return hr;
        ID3D12CommandList* const lists[] = {list_.Get()};
        queue_->ExecuteCommandLists(1, lists);
        b.submitted = ++last_submitted_;
        return queue_->Signal(fence_.Get(), b.submitted);
    }

    // the display's levels, read again once the window is on another or
    // Windows' displays changed (HDR switched on or off among it)
    void FollowDisplay() {
        const HMONITOR monitor = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
        if (factory_ && monitor == monitor_ && factory_->IsCurrent()) return;
        monitor_ = monitor;
        factory_ = NewFactory();
        if (!factory_) return;
        display_ = ReadDisplay(factory_.Get(), monitor);
        g_showing.store(display_.hdr, std::memory_order_relaxed);
        if (display_.hdr)
            REXLOG_INFO("native_hdr: the display is in HDR, SDR white {:.0f} nits, peak {:.0f}",
                        display_.sdr_white, display_.peak);
        else
            REXLOG_INFO("native_hdr: the display isn't in HDR, so the picture is shown as SDR");
    }

    void WaitFor(UINT64 value) {
        if (!fence_ || fence_->GetCompletedValue() >= value) return;
        if (SUCCEEDED(fence_->SetEventOnCompletion(value, fence_event_)))
            WaitForSingleObject(fence_event_, INFINITE);
    }
    void WaitForAll() { WaitFor(last_submitted_); }

    std::atomic<ULONG> refs_{1};
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    HWND hwnd_;
    ComPtr<IDXGISwapChain3> real_;
    DXGI_FORMAT format_;
    std::vector<Buffer> buffers_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> pipeline_;
    ComPtr<ID3D12DescriptorHeap> rtvs_, srvs_;
    ComPtr<ID3D12GraphicsCommandList> list_;
    ComPtr<ID3D12Fence> fence_;
    HANDLE fence_event_ = nullptr;
    UINT64 last_submitted_ = 0;
    ComPtr<IDXGIFactory1> factory_;
    HMONITOR monitor_ = nullptr;
    Display display_;
};

using CreateForHwnd = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND,
                                                  const DXGI_SWAP_CHAIN_DESC1*,
                                                  const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*,
                                                  IDXGIOutput*, IDXGISwapChain1**);
// IDXGIFactory2::CreateSwapChainForHwnd's place in its vtable
constexpr size_t kCreateForHwndSlot = 15;

CreateForHwnd g_create_for_hwnd = nullptr;
IDXGIFactory2* g_factory = nullptr;
ID3D12Device* g_device = nullptr;

HRESULT STDMETHODCALLTYPE CreateHdrForHwnd(IDXGIFactory2* self, IUnknown* queue, HWND hwnd,
                                           const DXGI_SWAP_CHAIN_DESC1* desc,
                                           const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen,
                                           IDXGIOutput* restrict_to, IDXGISwapChain1** out) {
    // every factory in the process shares the vtable
    if (self == g_factory && desc && out) {
        DXGI_SWAP_CHAIN_DESC1 wide = *desc;
        wide.Format = kOutputFormat;
        ComPtr<ID3D12CommandQueue> direct;
        ComPtr<IDXGISwapChain1> made;
        ComPtr<IDXGISwapChain3> real;
        HRESULT hr = queue->QueryInterface(IID_PPV_ARGS(&direct));
        if (SUCCEEDED(hr))
            hr = g_create_for_hwnd(self, queue, hwnd, &wide, fullscreen, restrict_to, &made);
        if (SUCCEEDED(hr)) hr = made.As(&real);
        if (SUCCEEDED(hr)) {
            // a window has one swap chain at a time: let go of here, so that
            // the plain one below can be made if this fails
            made.Reset();
            if (ComPtr<HdrSwapChain> s = HdrSwapChain::Create(g_device, direct.Get(), hwnd,
                                                              std::move(real), desc->Format)) {
                *out = s.Detach();
                return S_OK;
            }
        } else {
            REXLOG_WARN("native_hdr: no HDR swap chain ({:#x})", uint32_t(hr));
        }
        REXLOG_WARN("native_hdr: the window stays SDR");
    }
    return g_create_for_hwnd(self, queue, hwnd, desc, fullscreen, restrict_to, out);
}

}  // namespace

void Install(IDXGIFactory2* factory, ID3D12Device* device) {
    g_factory = factory;
    g_device = device;
    if (g_create_for_hwnd) return;
    void** const slot = *reinterpret_cast<void***>(factory) + kCreateForHwndSlot;
    DWORD was = 0;
    if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &was)) {
        REXLOG_WARN("native_hdr: couldn't replace the swap chain ({}); the window stays SDR",
                    GetLastError());
        return;
    }
    g_create_for_hwnd = reinterpret_cast<CreateForHwnd>(*slot);
    *slot = reinterpret_cast<void*>(&CreateHdrForHwnd);
    VirtualProtect(slot, sizeof(*slot), was, &was);
}

bool Showing() { return g_showing.load(std::memory_order_relaxed); }

}  // namespace band3::render::hdr

#else

namespace band3::render::hdr {
void Install(IDXGIFactory2*, ID3D12Device*) {}
bool Showing() { return false; }
}  // namespace band3::render::hdr

#endif
