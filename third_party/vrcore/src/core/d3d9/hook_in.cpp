// vrcore D3D9 hook-in. See hook_in.h. Source: batman_asylum/src/game/asylum/d3d9_bridge.cpp (native9Ex route,
// 0.1.2 HEADSET); the 9On12 rollback route and every Asylum-only feature (HUD, DLSS, markers, bats) stay in Asylum.
#include "hook_in.h"

#include "managed9.h"
#include "native9_bridge.h"
#include "core/framework/framework.h"
#include "core/gfx/hud_capture.h"
#include "core/hooks/d3d11_hook.h"
#include "core/ui/overlay.h"
#include "core/util/log.h"
#include "core/vr/openxr_runtime.h"

#include <MinHook.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <atomic>

using Microsoft::WRL::ComPtr;
extern "C" DWORD WINAPI AA_Identity();   // vrcore_entry (dllmain.cpp): 0 starting, 1 this game, 2 another exe

namespace bvr::d3d9 {
namespace managed9 = bvr::aa::managed9;
namespace native9 = bvr::aa::native9;
namespace {

std::atomic<bool> g_enabled{false};
Hooks g_hooks{};
std::atomic<unsigned> g_frames{0}, g_failures{0};
HMODULE g_system9 = nullptr;
IDirect3DDevice9* g_device = nullptr;
HWND g_window = nullptr;
bool g_dead = false;

using PresentFn = HRESULT(WINAPI*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using ResetFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
PresentFn g_present = nullptr;
ResetFn g_reset = nullptr;

bool checked(HRESULT hr, const char* stage) {
    if (FAILED(hr)) {
        if (++g_failures <= 8) BVR_LOG("[d3d9] %s failed: 0x%08lx", stage, hr);
        return false;
    }
    return true;
}

HMODULE system9() {
    if (!g_system9) {
        wchar_t path[MAX_PATH]{};
        GetSystemDirectoryW(path, MAX_PATH);
        wcscat_s(path, L"\\d3d9.dll");
        g_system9 = LoadLibraryW(path);
    }
    return g_system9;
}

// The runtime owns pacing (VR_ESSENTIALS 4): the desktop Present must never wait for the monitor.
void prepare_present(D3DPRESENT_PARAMETERS* pp) {
    if (pp) pp->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
}

// The core's headset path takes an IDXGISwapChain. This stand-in only answers the questions the core asks
// (device, buffer 0, description); it never presents or resizes anything - D3D9 owns those.
class Frame final : public IDXGISwapChain {
    std::atomic<ULONG> refs{1};
public:
    ComPtr<ID3D11Texture2D> image;
    DXGI_SWAP_CHAIN_DESC desc{};
    Frame(ID3D11Texture2D* tex, HWND window) : image(tex) {
        D3D11_TEXTURE2D_DESC d{};
        tex->GetDesc(&d);
        desc.BufferDesc.Width = d.Width; desc.BufferDesc.Height = d.Height; desc.BufferDesc.Format = d.Format;
        desc.SampleDesc = {1, 0}; desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 1; desc.OutputWindow = window; desc.Windowed = TRUE; desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    }
    HRESULT WINAPI QueryInterface(REFIID iid, void** p) override {
        if (!p) return E_POINTER;
        *p = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDXGIObject) || iid == __uuidof(IDXGIDeviceSubObject) ||
            iid == __uuidof(IDXGISwapChain)) {
            *p = static_cast<IDXGISwapChain*>(this); AddRef(); return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG WINAPI AddRef() override { return ++refs; }
    ULONG WINAPI Release() override { const ULONG n = --refs; if (!n) delete this; return n; }
    HRESULT WINAPI SetPrivateData(REFGUID, UINT, const void*) override { return E_NOTIMPL; }
    HRESULT WINAPI SetPrivateDataInterface(REFGUID, const IUnknown*) override { return E_NOTIMPL; }
    HRESULT WINAPI GetPrivateData(REFGUID, UINT*, void*) override { return E_NOTIMPL; }
    HRESULT WINAPI GetParent(REFIID, void**) override { return E_NOINTERFACE; }
    HRESULT WINAPI GetDevice(REFIID iid, void** p) override {
        if (!image) return DXGI_ERROR_INVALID_CALL;
        ComPtr<ID3D11Device> d; image->GetDevice(&d); return d->QueryInterface(iid, p);
    }
    HRESULT WINAPI Present(UINT, UINT) override { return E_NOTIMPL; }
    HRESULT WINAPI GetBuffer(UINT index, REFIID iid, void** p) override {
        return index || !image ? DXGI_ERROR_INVALID_CALL : image->QueryInterface(iid, p);
    }
    HRESULT WINAPI SetFullscreenState(BOOL, IDXGIOutput*) override { return E_NOTIMPL; }
    HRESULT WINAPI GetFullscreenState(BOOL* b, IDXGIOutput** out) override { if (b) *b = FALSE; if (out) *out = nullptr; return S_OK; }
    HRESULT WINAPI GetDesc(DXGI_SWAP_CHAIN_DESC* d) override { if (!d) return E_POINTER; *d = desc; return S_OK; }
    HRESULT WINAPI ResizeBuffers(UINT, UINT, UINT, DXGI_FORMAT, UINT) override { return E_NOTIMPL; }
    HRESULT WINAPI ResizeTarget(const DXGI_MODE_DESC*) override { return E_NOTIMPL; }
    HRESULT WINAPI GetContainingOutput(IDXGIOutput**) override { return E_NOTIMPL; }
    HRESULT WINAPI GetFrameStatistics(DXGI_FRAME_STATISTICS*) override { return E_NOTIMPL; }
    HRESULT WINAPI GetLastPresentCount(UINT* p) override { if (p) *p = g_frames.load(); return p ? S_OK : E_POINTER; }
};
Frame* g_frame = nullptr;
UINT g_lastW = 0, g_lastH = 0;

void release_frame() {
    if (g_frame) { g_frame->Release(); g_frame = nullptr; }
}

bool adopt(IDirect3DDevice9* dev) {
    if (!managed9::native_device(dev)) return false;
    if (!native9::adopt(dev)) return false;
    static bool logged = false;
    if (!logged) {
        logged = true;
        D3DDEVICE_CREATION_PARAMETERS cp{};
        dev->GetCreationParameters(&cp);
        g_window = cp.hFocusWindow;
        BVR_LOG("[d3d9] D3D9Ex -> D3D11 picture sharing on the same GPU active (window %p)", g_window);
        if (g_hooks.on_device) g_hooks.on_device(dev, native9::device());
    }
    return true;
}

// Take the finished game picture and hand it to the headset path. True = it went.
bool send(IDirect3DDevice9* dev) {
    if (g_dead || !adopt(dev)) return false;
    if (g_hooks.before_send && !g_hooks.before_send(dev)) return false;
    ComPtr<IDirect3DSurface9> surface;
    if (!checked(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &surface), "game back buffer")) return false;
    const unsigned slot = g_hooks.picture_slot ? (g_hooks.picture_slot() ? 1u : 0u) : 0u;
    ID3D11Texture2D* shared = native9::colour(surface.Get(), slot);
    if (!shared) return false;
    D3D11_TEXTURE2D_DESC d{};
    shared->GetDesc(&d);
    if (g_lastW && (d.Width != g_lastW || d.Height != g_lastH)) {
        BVR_LOG("[d3d9] game picture %ux%u -> %ux%u", g_lastW, g_lastH, d.Width, d.Height);
        vr::on_resize(d.Width, d.Height, d.Format);
        overlay::on_resize();
    } else if (!g_lastW) {
        BVR_LOG("[d3d9] first game picture %ux%u format %u", d.Width, d.Height, unsigned(d.Format));
    }
    g_lastW = d.Width; g_lastH = d.Height;
    release_frame();
    g_frame = new Frame(shared, g_window);
    ++g_frames;
    d3d11_hook::process_bridge_frame(g_frame);
    return native9::finish_reads();
}

HRESULT WINAPI present_hook(IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty) {
    if (dev != g_device) return g_present(dev, src, dst, wnd, dirty);
    const bool sent = send(dev);
    if (g_hooks.after_send) g_hooks.after_send(dev, sent);
    if (sent && g_hooks.skip_desktop_present && g_hooks.skip_desktop_present()) return S_OK;
    const HRESULT hr = g_present(dev, src, dst, wnd, dirty);
    if (FAILED(hr) && ++g_failures <= 8) BVR_LOG("[d3d9] game Present failed 0x%08lx", hr);
    return hr;
}

HRESULT WINAPI reset_hook(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    if (dev != g_device) return g_reset(dev, pp);
    if (g_hooks.on_reset) g_hooks.on_reset(dev, pp);
    if (native9::device() && !native9::drain()) { g_dead = true; BVR_LOG("[d3d9] drain before Reset failed - VR stopped"); return D3DERR_DEVICELOST; }
    if (pp) vr::on_resize(pp->BackBufferWidth, pp->BackBufferHeight, 0);
    overlay::on_resize();
    hud::release_resources();
    release_frame();
    g_lastW = g_lastH = 0;
    if (native9::device()) native9::reset();
    const UINT asked = pp ? pp->PresentationInterval : 0;
    prepare_present(pp);
    const HRESULT hr = g_reset(dev, pp);
    BVR_LOG("[d3d9] game Reset %ux%u interval 0x%x -> 0x%x: 0x%08lx", pp ? pp->BackBufferWidth : 0,
            pp ? pp->BackBufferHeight : 0, asked, pp ? pp->PresentationInterval : 0, hr);
    return hr;
}

HRESULT create_device(IDirect3D9* d, UINT adapter, D3DDEVTYPE type, HWND wnd, DWORD behavior,
                      D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out, IDirect3D9* logical) {
    const UINT asked = pp ? pp->PresentationInterval : 0;
    if (!g_device) prepare_present(pp);
    ComPtr<IDirect3D9Ex> ex;
    HRESULT hr;
    if (SUCCEEDED(d->QueryInterface(IID_PPV_ARGS(&ex)))) {
        ComPtr<IDirect3DDevice9Ex> exDevice;
        hr = ex->CreateDeviceEx(adapter, type, wnd, behavior, pp, nullptr, &exDevice);
        if (SUCCEEDED(hr) && out) *out = managed9::wrap(exDevice.Get(), logical);
    } else {
        hr = d->CreateDevice(adapter, type, wnd, behavior, pp, out);
    }
    if (FAILED(hr)) {
        BVR_LOG("[d3d9] game CreateDevice adapter %u flags 0x%x %ux%u windowed %u format %u -> 0x%08lx", adapter, behavior,
                pp ? pp->BackBufferWidth : 0, pp ? pp->BackBufferHeight : 0, pp ? pp->Windowed : 0, pp ? pp->BackBufferFormat : 0, hr);
        return hr;
    }
    if (!out || !*out) return hr;
    if (g_device && g_device != *out) { BVR_LOG("[d3d9] another game device left untouched"); return hr; }
    g_device = *out;
    BVR_LOG("[d3d9] game device: adapter %u flags 0x%x %ux%u windowed %u, interval 0x%x -> 0x%x (desktop V-sync off)",
            adapter, behavior, pp ? pp->BackBufferWidth : 0, pp ? pp->BackBufferHeight : 0, pp ? pp->Windowed : 0,
            asked, pp ? pp->PresentationInterval : 0);
    if (!adopt(g_device)) BVR_LOG("[d3d9] picture sharing NOT available - game stays flat");
    auto** v = *reinterpret_cast<void***>(g_device);
    if (MH_CreateHook(v[17], reinterpret_cast<void*>(present_hook), reinterpret_cast<void**>(&g_present)) != MH_OK ||
        MH_CreateHook(v[16], reinterpret_cast<void*>(reset_hook), reinterpret_cast<void**>(&g_reset)) != MH_OK) {
        BVR_LOG("[d3d9] Present/Reset hooks unavailable - game stays flat");
        return hr;
    }
    MH_QueueEnableHook(v[17]);
    MH_QueueEnableHook(v[16]);
    MH_ApplyQueued();
    BVR_LOG("[d3d9] Present + Reset hooked");
    return hr;
}

// A COM wrapper per factory (Asylum): system factories can call CreateDevice through different code inside;
// one process-wide trampoline on a second factory recursed into our first hook.
class Factory final : public IDirect3D9 {
    std::atomic<ULONG> refs{1};
    ComPtr<IDirect3D9> real;
public:
    explicit Factory(IDirect3D9* owned) { real.Attach(owned); }
    HRESULT WINAPI QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDirect3D9)) { *out = static_cast<IDirect3D9*>(this); AddRef(); return S_OK; }
        return E_NOINTERFACE;
    }
    ULONG WINAPI AddRef() override { return ++refs; }
    ULONG WINAPI Release() override { const ULONG n = --refs; if (!n) delete this; return n; }
    HRESULT WINAPI RegisterSoftwareDevice(void* p) override { return real->RegisterSoftwareDevice(p); }
    UINT WINAPI GetAdapterCount() override { return real->GetAdapterCount(); }
    HRESULT WINAPI GetAdapterIdentifier(UINT a, DWORD f, D3DADAPTER_IDENTIFIER9* p) override { return real->GetAdapterIdentifier(a, f, p); }
    UINT WINAPI GetAdapterModeCount(UINT a, D3DFORMAT f) override { return real->GetAdapterModeCount(a, f); }
    HRESULT WINAPI EnumAdapterModes(UINT a, D3DFORMAT f, UINT m, D3DDISPLAYMODE* p) override { return real->EnumAdapterModes(a, f, m, p); }
    HRESULT WINAPI GetAdapterDisplayMode(UINT a, D3DDISPLAYMODE* p) override { return real->GetAdapterDisplayMode(a, p); }
    HRESULT WINAPI CheckDeviceType(UINT a, D3DDEVTYPE t, D3DFORMAT f, D3DFORMAT b, BOOL w) override { return real->CheckDeviceType(a, t, f, b, w); }
    HRESULT WINAPI CheckDeviceFormat(UINT a, D3DDEVTYPE t, D3DFORMAT f, DWORD u, D3DRESOURCETYPE r, D3DFORMAT c) override { return real->CheckDeviceFormat(a, t, f, u, r, c); }
    HRESULT WINAPI CheckDeviceMultiSampleType(UINT a, D3DDEVTYPE t, D3DFORMAT f, BOOL w, D3DMULTISAMPLE_TYPE m, DWORD* q) override { return real->CheckDeviceMultiSampleType(a, t, f, w, m, q); }
    HRESULT WINAPI CheckDepthStencilMatch(UINT a, D3DDEVTYPE t, D3DFORMAT f, D3DFORMAT r, D3DFORMAT z) override { return real->CheckDepthStencilMatch(a, t, f, r, z); }
    HRESULT WINAPI CheckDeviceFormatConversion(UINT a, D3DDEVTYPE t, D3DFORMAT s, D3DFORMAT d) override { return real->CheckDeviceFormatConversion(a, t, s, d); }
    HRESULT WINAPI GetDeviceCaps(UINT a, D3DDEVTYPE t, D3DCAPS9* p) override { return real->GetDeviceCaps(a, t, p); }
    HMONITOR WINAPI GetAdapterMonitor(UINT a) override { return real->GetAdapterMonitor(a); }
    HRESULT WINAPI CreateDevice(UINT a, D3DDEVTYPE t, HWND w, DWORD b, D3DPRESENT_PARAMETERS* p, IDirect3DDevice9** d) override {
        return create_device(real.Get(), a, t, w, b, p, d, this);
    }
};

using CreateFn = IDirect3D9*(WINAPI*)(UINT);
CreateFn g_realCreate = nullptr;   // what the stand-in would have called (system d3d9 or a chained wrapper)

} // namespace

void enable(const Hooks& hooks) {
    g_hooks = hooks;
    g_enabled.store(true);
}
bool enabled() { return g_enabled.load(); }
IDirect3DDevice9* game_device() { return g_device; }
ID3D11Device* bridge_device() { return native9::device(); }
unsigned frames_sent() { return g_frames.load(); }
unsigned failures() { return g_failures.load(); }

IDirect3D9* WINAPI create(UINT sdk) {
    // The stand-in loaded the mod under the loader lock; the core starts on its own thread. Wait for it (Asylum: 10 s).
    const ULONGLONG deadline = GetTickCount64() + 10000;
    while (AA_Identity() != 2 && framework::state() == 0 && GetTickCount64() < deadline) Sleep(1);
    HMODULE sys = system9();
    const CreateFn native = g_realCreate ? g_realCreate
                                         : (sys ? reinterpret_cast<CreateFn>(GetProcAddress(sys, "Direct3DCreate9")) : nullptr);
    if (!g_enabled.load() || AA_Identity() != 1 || framework::state() != 1) {
        BVR_LOG("[d3d9] Direct3DCreate9 passed through unchanged (enabled %d, identity %lu, core %d)", g_enabled.load() ? 1 : 0,
                AA_Identity(), framework::state());
        return native ? native(sdk) : nullptr;
    }
    using CreateExFn = HRESULT(WINAPI*)(UINT, IDirect3D9Ex**);
    const auto createEx = sys ? reinterpret_cast<CreateExFn>(GetProcAddress(sys, "Direct3DCreate9Ex")) : nullptr;
    IDirect3D9Ex* ex = nullptr;
    if (createEx && SUCCEEDED(createEx(sdk, &ex)) && ex) {
        BVR_LOG("[d3d9] Direct3DCreate9(%u): D3D9Ex factory with managed-resource wrapper", sdk);
        return new Factory(ex);
    }
    BVR_LOG("[d3d9] D3D9Ex not available - game stays flat");
    return native ? native(sdk) : nullptr;
}

} // namespace bvr::d3d9

// The stand-in d3d9.dll (vrcore_add_proxy ... d3d9) asks the mod DLL for replacements of its exports.
// Only a mod that calls bvr::d3d9::enable gets this object linked in (enable lives in the same file).
extern "C" __declspec(dllexport) void* __cdecl vrcore_proxy_override(const char* name, void* real) {
    if (name && strcmp(name, "Direct3DCreate9") == 0) {
        bvr::d3d9::g_realCreate = reinterpret_cast<bvr::d3d9::CreateFn>(real);
        return reinterpret_cast<void*>(&bvr::d3d9::create);
    }
    return nullptr;
}
