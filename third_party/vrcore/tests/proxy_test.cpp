// Loads each generated stand-in from build/proxies/<config>, checks it forwards (calls a real export through it) and
// reports which real DLL it chained to. No game involved.
#include <windows.h>
#include <dxgi.h>
#include <cstdio>

static HMODULE load(const wchar_t* dir, const wchar_t* name) {
    wchar_t p[MAX_PATH];
    swprintf_s(p, L"%ls\\%ls", dir, name);
    HMODULE m = LoadLibraryW(p);
    if (!m) wprintf(L"%ls: LOAD FAIL %lu (%ls)\n", name, GetLastError(), p);
    return m;
}

static const wchar_t* real_of(HMODULE m) {
    auto r = reinterpret_cast<const wchar_t*>(GetProcAddress(m, "VRCORE_ProxyReal"));
    return r ? r : L"?";
}

int wmain(int argc, wchar_t** argv) {
    const wchar_t* dir = argc > 1 ? argv[1] : L".";
    int fails = 0;
    if (HMODULE m = load(dir, L"dxgi.dll")) {
        using Fn = HRESULT(WINAPI*)(REFIID, void**);
        auto f = reinterpret_cast<Fn>(GetProcAddress(m, "CreateDXGIFactory1"));
        IDXGIFactory1* fac = nullptr;
        const HRESULT hr = f ? f(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&fac)) : E_FAIL;
        wprintf(L"dxgi: CreateDXGIFactory1 hr=0x%08lX factory=%p -> %ls\n", hr, fac, real_of(m));
        if (FAILED(hr) || !fac) ++fails; else fac->Release();
    } else ++fails;
    if (HMODULE m = load(dir, L"version.dll")) {
        using Fn = DWORD(WINAPI*)(LPCWSTR, LPDWORD);
        auto f = reinterpret_cast<Fn>(GetProcAddress(m, "GetFileVersionInfoSizeW"));
        DWORD h = 0;
        const DWORD n = f ? f(L"kernel32.dll", &h) : 0;
        wprintf(L"version: GetFileVersionInfoSizeW(kernel32) = %lu -> %ls\n", n, real_of(m));
        if (!n) ++fails;
    } else ++fails;
    if (HMODULE m = load(dir, L"d3d9.dll")) {
        using Fn = IUnknown*(WINAPI*)(UINT);
        auto f = reinterpret_cast<Fn>(GetProcAddress(m, "Direct3DCreate9"));
        IUnknown* d = f ? f(32) : nullptr;   // D3D_SDK_VERSION
        wprintf(L"d3d9: Direct3DCreate9 = %p -> %ls\n", d, real_of(m));
        if (!d) ++fails; else d->Release();
    } else ++fails;
    wprintf(L"%ls\n", fails ? L"PROXY TEST FAILED" : L"PROXY TEST PASS");
    return fails;
}
