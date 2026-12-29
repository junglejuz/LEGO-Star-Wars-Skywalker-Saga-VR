// vrcore stand-in DLL (loader), 2026-12-09. One source for every stand-in name; the export list comes from
// tools/gen_proxy.py (src/proxy/gen/<name>/). Framework rules (pipeline/phaseA/NOTES.md): CHAIN-LOAD - if
// <name>_chain.dll sits next to the game (ReShade, an ASI loader or another mod renamed out of the way) it is the "real"
// DLL, else the Windows copy; never do real work under the loader lock; the flat game stays untouched unless this is a
// VR launch. Sources: AC4VR version_proxy (x86 jump stubs, VR=1 launch key), Nioh 3 proxy (chain copy), Odyssey dxgi.
//
// Build-time settings (vrcore_add_proxy in CMake):
//   VRP_MOD_DLL      mod DLL next to the game to load for VR launches (e.g. L"ac4vr.dll"); undefined = forward only
//   VRP_LAUNCH_INI   launcher ini relative to the game folder (e.g. L"ac4vr\\launch.ini")
//   VRP_INI_SECTION  its section; key VR=1 means "VR launch" (the VR launcher writes it, sets 0 after the game exits)
//   VRP_TOKEN_ENV    optional environment variable that also means "VR launch" when set to 1
// A mod can replace any export (Direct3DCreate9, CreateDXGIFactory*, ...) by exporting
//   extern "C" void* __cdecl vrcore_proxy_override(const char* exportName, void* real);
// returning its own function (or nullptr = keep the real one). Called once per export right after the mod loads.
#include <windows.h>
#include <cwchar>
#include "exports.h"

#if defined(_M_X64)
#define VRP_COUNT VRP_COUNT64
#define vrp_ordinals vrp_ordinals64
#define vrp_names vrp_names64
#else
#define VRP_COUNT VRP_COUNT32
#define vrp_ordinals vrp_ordinals32
#define vrp_names vrp_names32
#endif

extern "C" void* vrp_real[VRP_COUNT] = {};

// The installer recognises our stand-in by this export (and reads which chain copy it found from the log).
extern "C" __declspec(dllexport) const char VRCORE_ProxyMarker[] = "[vrcore-proxy]";
extern "C" __declspec(dllexport) wchar_t VRCORE_ProxyReal[MAX_PATH] = {};   // what we forward to (diagnostics)

namespace {

HMODULE g_self = nullptr;

void exe_dir(wchar_t* out) {
    GetModuleFileNameW(nullptr, out, MAX_PATH);
    if (wchar_t* e = wcsrchr(out, L'\\')) e[1] = 0;
}

HMODULE load_real() {
    wchar_t chain[MAX_PATH]{};
    exe_dir(chain);
    wcscat_s(chain, VRP_BASE);
    wcscat_s(chain, L"_chain.dll");
    if (GetFileAttributesW(chain) != INVALID_FILE_ATTRIBUTES) {
        if (HMODULE m = LoadLibraryW(chain)) {
            if (m != g_self) { wcscpy_s(VRCORE_ProxyReal, chain); return m; }
            FreeLibrary(m);
        }
    }
    wchar_t sys[MAX_PATH]{};
    GetSystemDirectoryW(sys, MAX_PATH);   // SysWOW64 for a 32-bit process
    wcscat_s(sys, L"\\");
    wcscat_s(sys, VRP_DLL);
    wcscpy_s(VRCORE_ProxyReal, sys);
    return LoadLibraryW(sys);
}

#ifdef VRP_MOD_DLL
bool vr_launch() {
#ifdef VRP_TOKEN_ENV
    wchar_t env[8]{};
    if (GetEnvironmentVariableW(VRP_TOKEN_ENV, env, 8) && env[0] == L'1') return true;
#endif
#ifdef VRP_LAUNCH_INI
    wchar_t ini[MAX_PATH]{};
    exe_dir(ini);
    wcscat_s(ini, VRP_LAUNCH_INI);
    return GetPrivateProfileIntW(VRP_INI_SECTION, L"VR", 0, ini) != 0;
#else
    return false;
#endif
}

void load_mod() {
    if (!vr_launch()) return;
    wchar_t mod[MAX_PATH]{};
    exe_dir(mod);
    wcscat_s(mod, VRP_MOD_DLL);
    HMODULE m = LoadLibraryW(mod);   // its DllMain only starts a thread; the real work runs off the loader lock
    if (!m) return;
    using Override = void*(__cdecl*)(const char*, void*);
    const auto over = reinterpret_cast<Override>(GetProcAddress(m, "vrcore_proxy_override"));
    if (!over) return;
    for (int i = 0; i < VRP_COUNT; ++i)
        if (vrp_names[i])
            if (void* p = over(vrp_names[i], vrp_real[i])) vrp_real[i] = p;
}
#endif

} // namespace

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID) {
    if (why != DLL_PROCESS_ATTACH) return TRUE;
    g_self = h;
    DisableThreadLibraryCalls(h);
    HMODULE real = load_real();
    if (!real) return TRUE;   // nothing to forward to: calls land on null and fail - same as a missing DLL
    for (int i = 0; i < VRP_COUNT; ++i)
        vrp_real[i] = reinterpret_cast<void*>(
            vrp_names[i] ? GetProcAddress(real, vrp_names[i]) : GetProcAddress(real, MAKEINTRESOURCEA(vrp_ordinals[i])));
#ifdef VRP_MOD_DLL
    load_mod();
#endif
    return TRUE;
}
