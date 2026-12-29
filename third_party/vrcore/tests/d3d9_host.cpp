// vrcore D3D9 hook-in test host (Phase C, 2026-12-09). Stands in for a D3D9 game: loads d3d9.dll from its own folder
// (the mod's stand-in), creates a windowed device, uses a managed texture, presents coloured frames, resets once
// (size change), presents again. Copy it next to the stand-in + mod DLL under the game's exe name, set the mod's token
// env var (and XR_RUNTIME_JSON for the fake headset), run:  host.exe [seconds=40]. Exit code 0 = every call succeeded.
#include <windows.h>
#include <d3d9.h>
#include <cstdio>
#include <cstdlib>

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

int wmain(int argc, wchar_t** argv) {
    const int seconds = argc > 1 ? _wtoi(argv[1]) : 40;
    WNDCLASSW wc{}; wc.lpfnWndProc = wndproc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"vrcore_d3d9_host";
    RegisterClassW(&wc);
    HWND wnd = CreateWindowW(wc.lpszClassName, L"vrcore d3d9 host", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 1296, 759, nullptr, nullptr, wc.hInstance, nullptr);
    HMODULE d9 = LoadLibraryW(L"d3d9.dll");
    wchar_t loaded[MAX_PATH]{}; GetModuleFileNameW(d9, loaded, MAX_PATH);
    wprintf(L"d3d9.dll loaded from %ls\n", loaded);
    using Create = IDirect3D9*(WINAPI*)(UINT);
    auto create = reinterpret_cast<Create>(GetProcAddress(d9, "Direct3DCreate9"));
    IDirect3D9* d3d = create ? create(D3D_SDK_VERSION) : nullptr;
    if (!d3d) { printf("FAIL Direct3DCreate9\n"); return 2; }
    D3DPRESENT_PARAMETERS pp{}; pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferWidth = 1280; pp.BackBufferHeight = 720; pp.hDeviceWindow = wnd; pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    IDirect3DDevice9* dev = nullptr;
    HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
    printf("CreateDevice 0x%08lx, interval after = 0x%x (0x80000000 = immediate: V-sync off)\n", hr, pp.PresentationInterval);
    if (FAILED(hr)) return 3;
    IDirect3DTexture9* managed = nullptr;   // D3D9Ex has no managed pool: the core's wrapper must keep this working
    hr = dev->CreateTexture(256, 256, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &managed, nullptr);
    D3DLOCKED_RECT lr{};
    if (SUCCEEDED(hr) && SUCCEEDED(managed->LockRect(0, &lr, nullptr, 0))) { memset(lr.pBits, 0x80, 256 * lr.Pitch); managed->UnlockRect(0); }
    printf("managed texture 0x%08lx\n", hr);
    int fails = 0, frames = 0; bool resetDone = false;
    const ULONGLONG start = GetTickCount64();
    while (GetTickCount64() - start < ULONGLONG(seconds) * 1000) {
        MSG m; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        if (!resetDone && GetTickCount64() - start > ULONGLONG(seconds) * 500) {   // halfway: Reset to a new size
            if (managed) { managed->Release(); managed = nullptr; }
            pp.BackBufferWidth = 1600; pp.BackBufferHeight = 900; pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
            hr = dev->Reset(&pp);
            printf("Reset 1600x900 0x%08lx, interval after = 0x%x\n", hr, pp.PresentationInterval);
            if (FAILED(hr)) ++fails;
            resetDone = true;
        }
        const float t = (GetTickCount64() - start) / 1000.f;
        const DWORD c = D3DCOLOR_XRGB(int(127 + 127 * sinf(t)), int(127 + 127 * sinf(t * 1.3f)), 160);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, c, 1.f, 0);
        D3DRECT box{ 100 + (frames * 4) % 900, 200, 300 + (frames * 4) % 900, 400 };   // a moving white box
        dev->Clear(1, &box, D3DCLEAR_TARGET, D3DCOLOR_XRGB(255, 255, 255), 1.f, 0);
        dev->BeginScene(); dev->EndScene();
        hr = dev->Present(nullptr, nullptr, nullptr, nullptr);
        if (FAILED(hr) && ++fails < 5) printf("Present 0x%08lx\n", hr);
        ++frames;
    }
    printf("frames %d in %d s, failures %d\n", frames, seconds, fails);
    if (managed) managed->Release();
    dev->Release(); d3d->Release();
    DestroyWindow(wnd);
    return fails ? 4 : 0;
}
