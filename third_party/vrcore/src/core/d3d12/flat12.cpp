// vrcore D3D12 flat screen in VR. See flat12.h. Source: acbf_resynced/src/dx12_hooks.cpp (hk_executeCommandLists,
// hk_present/hk_present1 with the PRESENTTEST skip and the same-back-buffer de-duplication for Streamline's proxy
// Present, init_vr_if_needed, the FLAT branch of on_present, before_resize drain).
#include "flat12.h"

#include "xr_d3d12.hpp"
#include "xr_d3d12_config.h"
#include "core/framework/command.h"
#include "core/util/config.h"
#include "core/util/diagnostics.h"
#include "core/util/log.h"
#include "core/vr/resolution.h"

#include <MinHook.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <atomic>
#include <mutex>

using Microsoft::WRL::ComPtr;

namespace bvr::d3d12::flat {
namespace {

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using ResizeFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using Resize1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*, IUnknown* const*);
using ExecFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);

PresentFn o_present = nullptr;
Present1Fn o_present1 = nullptr;
ResizeFn o_resize = nullptr;
Resize1Fn o_resize1 = nullptr;
ExecFn o_exec = nullptr;

std::atomic<ID3D12CommandQueue*> g_queue{nullptr};   // AddRef'd once, kept for the process
ComPtr<ID3D12Device> g_device;
OpenXRD3D12 g_xr;
bool g_initTried = false, g_ready = false;
HWND g_window = nullptr;
std::atomic<uint64_t> g_frames{0};
std::atomic<void (*)(IDXGISwapChain*)> g_hook{nullptr};
std::mutex g_mu;
ID3D12Resource* g_lastBb = nullptr;   // identity only (never dereferenced)
thread_local bool t_inPresent = false;

void STDMETHODCALLTYPE hk_exec(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* lists) {
    if (!g_queue.load(std::memory_order_relaxed) && q && q->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
        ID3D12CommandQueue* expected = nullptr;
        if (g_queue.compare_exchange_strong(expected, q)) {
            q->AddRef();
            BVR_LOG("[d3d12] game DIRECT queue %p (first ExecuteCommandLists on a direct queue)", q);
        }
    }
    o_exec(q, n, lists);
}

bool our_window(IDXGISwapChain* sc) {
    DXGI_SWAP_CHAIN_DESC d{};
    if (FAILED(sc->GetDesc(&d)) || !d.OutputWindow || d.BufferDesc.Width <= 2 || d.BufferDesc.Height <= 2) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(d.OutputWindow, &pid);
    if (pid != GetCurrentProcessId()) return false;
    if (!g_window) g_window = d.OutputWindow;
    return d.OutputWindow == g_window;
}

void init_if_needed(IDXGISwapChain3* sc) {
    // One try, then again every 5 s while it fails (headset not connected yet), like the D3D11 link's bring-up retry.
    static ULONGLONG s_nextTry = 0;
    if (g_ready || GetTickCount64() < s_nextTry) return;
    ID3D12CommandQueue* q = g_queue.load();
    if (!q) return;   // wait for the game's first direct-queue submission
    if (!g_device && (FAILED(sc->GetDevice(IID_PPV_ARGS(&g_device))) || !g_device)) return;
    s_nextTry = GetTickCount64() + 5000;
    if (g_initTried) g_xr.shutdown();   // a failed try may have left an instance behind
    const bool retry = g_initTried;
    g_initTried = true;
    const float scale = bvr::resolution::scale_pct() / 100.0f;
    g_ready = g_xr.initialize(g_device.Get(), q, scale, false);
    bvr::diagnostics::smoke_note(bvr::diagnostics::Smoke::Instance, g_ready || !g_xr.runtime_name().empty(),
                                 g_xr.runtime_name().empty() ? "no runtime" : g_xr.runtime_name().c_str());
    if (g_ready) {
        char sm[96];
        sprintf_s(sm, "%ux%u (headset size; flat screen copies the game picture into it)", g_xr.eye_width(), g_xr.eye_height());
        bvr::diagnostics::smoke_note(bvr::diagnostics::Smoke::EyeImages, true, sm);
        BVR_LOG("[d3d12] headset link ready: %ux%u per eye (%s)", g_xr.eye_width(), g_xr.eye_height(), g_xr.runtime_name().c_str());
    } else {
        static int s_fails = 0;
        if (++s_fails <= 3 || s_fails % 12 == 0)
            BVR_LOG("[d3d12] headset link NOT ready%s: %s - retrying every 5 s", retry ? " (retry)" : "", g_xr.error().c_str());
    }
}

// True = the headset frame got the picture.
bool on_present(IDXGISwapChain* raw) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!our_window(raw)) return false;
    ComPtr<IDXGISwapChain3> sc;
    if (FAILED(raw->QueryInterface(IID_PPV_ARGS(&sc))) || !sc) return false;
    ComPtr<ID3D12Resource> bb;
    if (FAILED(sc->GetBuffer(sc->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&bb))) || !bb) return false;
    if (bb.Get() == g_lastBb) return false;   // Streamline's proxy Present -> the real Present on the same buffer
    g_lastBb = bb.Get();
    bvr::command::poll_from_present(GetTickCount64());
    if (auto h = g_hook.load()) h(raw);
    static bool s_first = false;
    if (!s_first) {
        s_first = true;
        const auto d = bb->GetDesc();
        BVR_LOG("[d3d12] first game picture %llux%u format %u", (unsigned long long)d.Width, d.Height, unsigned(d.Format));
    }
    init_if_needed(sc.Get());
    if (!g_ready || !g_xr.ready()) return false;
    static bool s_session = false;
    if (g_xr.running() && !s_session) { s_session = true; bvr::diagnostics::smoke_note(bvr::diagnostics::Smoke::Session, true, "running"); }
    if (!g_xr.begin_frame().has_value()) return false;
    const auto fmt = bb->GetDesc().Format;
    const Transfer xfer = (fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) ? Transfer::Linear
                        : (fmt == DXGI_FORMAT_R10G10B10A2_UNORM) ? Transfer::Srgb : Transfer::Srgb;
    const bool ok = g_xr.submit_flat(bb.Get(), xfer, nullptr);
    if (ok) { ++g_frames; bvr::diagnostics::smoke_frame(); }
    return ok;
}

UINT sync_for_vr(UINT asked) { return g_ready ? 0u : asked; }   // the headset paces (VR_ESSENTIALS 4)

HRESULT STDMETHODCALLTYPE hk_present(IDXGISwapChain* sc, UINT sync, UINT flags) {
    if (t_inPresent || (flags & DXGI_PRESENT_TEST)) return o_present(sc, sync, flags);
    t_inPresent = true;
    on_present(sc);
    const HRESULT hr = o_present(sc, sync_for_vr(sync), flags);
    t_inPresent = false;
    return hr;
}
HRESULT STDMETHODCALLTYPE hk_present1(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* p) {
    if (t_inPresent || (flags & DXGI_PRESENT_TEST)) return o_present1(sc, sync, flags, p);
    t_inPresent = true;
    on_present(sc);
    const HRESULT hr = o_present1(sc, sync_for_vr(sync), flags, p);
    t_inPresent = false;
    return hr;
}

// DXGI refuses a resize while any back-buffer reference is held: finish our copies first (Black Flag before_resize).
void before_resize(IDXGISwapChain* sc, UINT w, UINT h) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!our_window(sc)) return;
    g_lastBb = nullptr;
    BVR_LOG("[d3d12] game ResizeBuffers %ux%u", w, h);
}
HRESULT STDMETHODCALLTYPE hk_resize(IDXGISwapChain* sc, UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT fl) {
    before_resize(sc, w, h);
    const HRESULT hr = o_resize(sc, n, w, h, f, fl);
    if (FAILED(hr)) BVR_LOG("[d3d12] ResizeBuffers failed 0x%08lx", hr);
    return hr;
}
HRESULT STDMETHODCALLTYPE hk_resize1(IDXGISwapChain3* sc, UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT fl, const UINT* m, IUnknown* const* q) {
    before_resize(sc, w, h);
    const HRESULT hr = o_resize1(sc, n, w, h, f, fl, m, q);
    if (FAILED(hr)) BVR_LOG("[d3d12] ResizeBuffers1 failed 0x%08lx", hr);
    return hr;
}

bool hook(void* target, void* detour, void** orig, const char* name) {
    const MH_STATUS s = MH_CreateHook(target, detour, orig);
    if (s != MH_OK) { BVR_LOG("[d3d12] hook %s failed: %s", name, MH_StatusToString(s)); return false; }
    MH_QueueEnableHook(target);
    return true;
}

} // namespace

bool install() {
    {   // RUNTIMEINI for the D3D12 link (the D3D11 link does this in vr::init_instance)
        const std::wstring rj = bvr::config::get_string(L"RuntimeJson", L"");
        if (!rj.empty()) config().runtime_json = rj;
    }
    HMODULE d12 = LoadLibraryW(L"d3d12.dll");
    HMODULE dx = LoadLibraryW(L"dxgi.dll");
    auto createDevice = d12 ? reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(d12, "D3D12CreateDevice")) : nullptr;
    using FactoryFn = HRESULT(WINAPI*)(REFIID, void**);
    auto createFactory = dx ? reinterpret_cast<FactoryFn>(GetProcAddress(dx, "CreateDXGIFactory1")) : nullptr;
    if (!createDevice || !createFactory) { BVR_LOG("[d3d12] d3d12.dll / dxgi.dll not available"); return false; }

    ComPtr<ID3D12Device> dev;
    if (FAILED(createDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev)))) { BVR_LOG("[d3d12] throw-away device failed"); return false; }
    D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> q;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&q))) || FAILED(createFactory(IID_PPV_ARGS(&factory)))) {
        BVR_LOG("[d3d12] throw-away queue / factory failed"); return false;
    }
    WNDCLASSEXW wc{sizeof(wc)}; wc.lpfnWndProc = DefWindowProcW; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"VrcoreDx12Dummy";
    RegisterClassExW(&wc);
    HWND w = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 8, 8, nullptr, nullptr, wc.hInstance, nullptr);
    DXGI_SWAP_CHAIN_DESC1 sd{}; sd.Width = 8; sd.Height = 8; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 2; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> sc;
    const HRESULT hr = w ? factory->CreateSwapChainForHwnd(q.Get(), w, &sd, nullptr, nullptr, &sc) : E_FAIL;
    bool ok = false;
    if (SUCCEEDED(hr) && sc) {
        void** sv = *reinterpret_cast<void***>(sc.Get());
        void** qv = *reinterpret_cast<void***>(q.Get());
        ok = hook(sv[8], reinterpret_cast<void*>(&hk_present), reinterpret_cast<void**>(&o_present), "Present");
        ok = hook(sv[22], reinterpret_cast<void*>(&hk_present1), reinterpret_cast<void**>(&o_present1), "Present1") && ok;
        ok = hook(sv[13], reinterpret_cast<void*>(&hk_resize), reinterpret_cast<void**>(&o_resize), "ResizeBuffers") && ok;
        ok = hook(sv[39], reinterpret_cast<void*>(&hk_resize1), reinterpret_cast<void**>(&o_resize1), "ResizeBuffers1") && ok;
        ok = hook(qv[10], reinterpret_cast<void*>(&hk_exec), reinterpret_cast<void**>(&o_exec), "ExecuteCommandLists") && ok;
        ok = (MH_ApplyQueued() == MH_OK) && ok;
    } else {
        BVR_LOG("[d3d12] throw-away swapchain failed 0x%08lx", hr);
    }
    sc.Reset(); q.Reset(); dev.Reset(); factory.Reset();
    if (w) DestroyWindow(w);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    BVR_LOG("[d3d12] flat screen hooks %s (Present, Present1, ResizeBuffers, ResizeBuffers1, ExecuteCommandLists)",
            ok ? "installed" : "INCOMPLETE");
    return ok;
}

void set_present_hook(void (*fn)(IDXGISwapChain*)) { g_hook.store(fn); }
ID3D12CommandQueue* game_queue() { return g_queue.load(); }
uint64_t frames_sent() { return g_frames.load(); }

} // namespace bvr::d3d12::flat
