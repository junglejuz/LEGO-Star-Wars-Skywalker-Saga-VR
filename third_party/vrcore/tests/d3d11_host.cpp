// vrcore D3D11 test host (Phase C, 2026-12-09). Stands in for a D3D11 game: loads the mod's stand-in DLL from its own folder
// (argument 2, default version.dll), creates a windowed D3D11 swapchain, presents coloured frames with a moving box, resizes
// once halfway (ResizeBuffers), presents again. Copy it next to the stand-in + mod DLL under the game's exe name, set the mod's
// token env var:  host.exe [seconds=30] [standin.dll] [twin]. Exit code 0 = every call succeeded.
// twin (CTXTWIN v5 test, 2026-12-11): at 1/4 of the run turn on multithread protection (d3d11 swaps the context's function table to
// its locked functions, as the headset runtime / OFXR do in games) and from then on also clear a texture every frame on a SECOND
// protected device (stands in for the runtime's own device sharing those functions). The log must show the swap hooked, game calls
// caught > 0 and other-context calls > 0 (mode 2 sends those straight through).
#include <windows.h>
#include <d3d11_4.h>
#include <dxgi.h>
#include <cmath>
#include <cstdio>

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

int wmain(int argc, wchar_t** argv) {
    const int seconds = argc > 1 ? _wtoi(argv[1]) : 30;
    const wchar_t* standin = argc > 2 ? argv[2] : L"version.dll";
    const bool twin = argc > 3 && !_wcsicmp(argv[3], L"twin");
    wchar_t full[MAX_PATH]{}; GetModuleFileNameW(nullptr, full, MAX_PATH);   // full path: Windows may already hold a
    if (wchar_t* sl = wcsrchr(full, L'\\')) { sl[1] = 0; wcscat_s(full, standin); }  // system copy of this name (version.dll)
    HMODULE p = LoadLibraryW(full);
    wchar_t loaded[MAX_PATH]{}; if (p) GetModuleFileNameW(p, loaded, MAX_PATH);
    wprintf(L"%ls loaded from %ls\n", standin, p ? loaded : L"(failed)");
    Sleep(500);   // the core starts on its own thread; a real game takes longer than this before its device
    WNDCLASSW wc{}; wc.lpfnWndProc = wndproc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"vrcore_d3d11_host";
    RegisterClassW(&wc);
    HWND wnd = CreateWindowW(wc.lpszClassName, L"vrcore d3d11 host", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 1296, 759, nullptr, nullptr, wc.hInstance, nullptr);
    DXGI_SWAP_CHAIN_DESC sd{}; sd.BufferCount = 2; sd.BufferDesc.Width = 1280; sd.BufferDesc.Height = 720;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.OutputWindow = wnd;
    sd.SampleDesc.Count = 1; sd.Windowed = TRUE; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain* sc = nullptr; ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, &ctx);
    printf("D3D11CreateDeviceAndSwapChain 0x%08lx\n", hr);
    if (FAILED(hr)) return 3;
    int fails = 0, frames = 0; bool resized = false, protectedOn = false; UINT w = 1280, h = 720;
    ID3D11Device* dev2 = nullptr; ID3D11DeviceContext* ctx2 = nullptr; ID3D11RenderTargetView* rtv2 = nullptr;
    const ULONGLONG start = GetTickCount64();
    while (GetTickCount64() - start < ULONGLONG(seconds) * 1000) {
        MSG m; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        if (!resized && GetTickCount64() - start > ULONGLONG(seconds) * 500) {
            ctx->ClearState(); ctx->Flush();
            w = 1600; h = 900;
            hr = sc->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0);
            printf("ResizeBuffers 1600x900 0x%08lx\n", hr);
            if (FAILED(hr)) ++fails;
            resized = true;
        }
        if (twin && !protectedOn && GetTickCount64() - start > ULONGLONG(seconds) * 250) {
            protectedOn = true;
            ID3D11Multithread* mt = nullptr;
            hr = ctx->QueryInterface(IID_PPV_ARGS(&mt));
            if (SUCCEEDED(hr)) { mt->SetMultithreadProtected(TRUE); mt->Release(); }
            printf("twin: game context protection on 0x%08lx\n", hr);
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev2, nullptr, &ctx2);
            if (SUCCEEDED(hr)) {
                ID3D11Multithread* mt2 = nullptr; if (SUCCEEDED(ctx2->QueryInterface(IID_PPV_ARGS(&mt2)))) { mt2->SetMultithreadProtected(TRUE); mt2->Release(); }
                D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = 64; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_RENDER_TARGET; ID3D11Texture2D* t2 = nullptr;
                if (SUCCEEDED(dev2->CreateTexture2D(&td, nullptr, &t2))) { dev2->CreateRenderTargetView(t2, nullptr, &rtv2); t2->Release(); }
            }
            printf("twin: second protected device 0x%08lx (game table %p, second table %p)\n", hr, *reinterpret_cast<void**>(ctx), ctx2 ? *reinterpret_cast<void**>(ctx2) : nullptr);
            if (FAILED(hr)) ++fails;
        }
        if (ctx2 && rtv2) { const float k[4] = {0, 0, 0, 1}; ctx2->ClearRenderTargetView(rtv2, k); ctx2->Flush(); }
        ID3D11Texture2D* bb = nullptr; ID3D11RenderTargetView* rtv = nullptr;
        sc->GetBuffer(0, IID_PPV_ARGS(&bb));
        if (bb) { dev->CreateRenderTargetView(bb, nullptr, &rtv); bb->Release(); }
        if (rtv) {
            const float t = (GetTickCount64() - start) / 1000.f;
            const float c[4] = {0.5f + 0.5f * sinf(t), 0.5f + 0.5f * sinf(t * 1.3f), 0.63f, 1};
            ctx->ClearRenderTargetView(rtv, c);
            ID3D11DeviceContext1* c1 = nullptr;   // a moving white box: ClearView on a rect
            if (SUCCEEDED(ctx->QueryInterface(IID_PPV_ARGS(&c1)))) {
                const float white[4] = {1, 1, 1, 1};
                D3D11_RECT r{LONG(100 + (frames * 4) % (w - 300)), 200, LONG(300 + (frames * 4) % (w - 300)), 400};
                c1->ClearView(rtv, white, &r, 1); c1->Release();
            }
            rtv->Release();
        }
        hr = sc->Present(1, 0);
        if (FAILED(hr) && ++fails < 5) printf("Present 0x%08lx\n", hr);
        ++frames;
    }
    printf("frames %d in %d s, failures %d\n", frames, seconds, fails);
    if (rtv2) rtv2->Release(); if (ctx2) ctx2->Release(); if (dev2) dev2->Release();
    ctx->ClearState(); ctx->Release(); sc->Release(); dev->Release();
    DestroyWindow(wnd);
    return fails ? 4 : 0;
}
