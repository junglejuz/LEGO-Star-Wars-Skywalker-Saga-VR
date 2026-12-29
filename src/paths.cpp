#include "paths.hpp"
#include <windows.h>
#include <shlobj.h>
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <cwchar>
#include <string>

namespace mod::paths {
namespace {
wchar_t g_data[MAX_PATH]{}, g_user[MAX_PATH]{};
char g_userA[MAX_PATH]{}, g_status[400] = "saves: the player's own folder";
std::atomic<unsigned> g_hits{0};
using FolderW = HRESULT(WINAPI*)(HWND, int, HANDLE, DWORD, LPWSTR);
using FolderA = HRESULT(WINAPI*)(HWND, int, HANDLE, DWORD, LPSTR);
FolderW o_w = nullptr; FolderA o_a = nullptr;
bool roaming(int csidl) { return (csidl & 0xFF) == CSIDL_APPDATA; }
HRESULT WINAPI h_w(HWND h, int c, HANDLE t, DWORD f, LPWSTR out) {
    if (roaming(c) && out) { ++g_hits; wcscpy_s(out, MAX_PATH, g_user); return S_OK; }
    return o_w(h, c, t, f, out);
}
HRESULT WINAPI h_a(HWND h, int c, HANDLE t, DWORD f, LPSTR out) {
    if (roaming(c) && out) { ++g_hits; strcpy_s(out, MAX_PATH, g_userA); return S_OK; }
    return o_a(h, c, t, f, out);
}
// The player's PCCONFIG.TXT is never written in VR: the game reads and saves a private copy (<data dir>\\PCCONFIG.TXT), made from his, with the VR lines changed.
bool g_bigWindow = false, g_bigFailed = false; wchar_t g_cfg[MAX_PATH]{}; std::atomic<bool> g_cfgBusy{false};
using CreateW = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE); using CreateA = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
CreateW o_cw = nullptr; CreateA o_ca = nullptr;
// Windows never lets a window grow past the monitor unless the window itself says it may: the game's own answer is corrected.
WNDPROC g_gameProc = nullptr; ATOM (WINAPI* o_reg)(const WNDCLASSEXA*) = nullptr;
LRESULT CALLBACK big_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    const LRESULT r = CallWindowProcA(g_gameProc, h, m, w, l);
    if (m == WM_GETMINMAXINFO && l && g_bigWindow) { auto* i = reinterpret_cast<MINMAXINFO*>(l); i->ptMaxTrackSize = {16384, 16384}; i->ptMaxSize = {16384, 16384}; }
    return r;
}
ATOM WINAPI h_reg(const WNDCLASSEXA* c) {
    if (!c || !c->lpfnWndProc || g_gameProc || IS_INTRESOURCE(c->lpszClassName) || strcmp(c->lpszClassName, "TTalesWindow")) return o_reg(c);
    WNDCLASSEXA mine = *c; g_gameProc = c->lpfnWndProc; mine.lpfnWndProc = &big_proc; return o_reg(&mine);
}
void make_cfg(const wchar_t* real) {
    std::string t; HANDLE f = o_cw(real, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f != INVALID_HANDLE_VALUE) { char b[8192]; DWORD n = 0; while (ReadFile(f, b, sizeof b, &n, nullptr) && n) t.append(b, n); CloseHandle(f); }
    if (t.size() > 65536) { g_cfg[0] = 0; return; }
    const bool fresh = t.empty(); if (fresh) t = "FileVersion\t\t\t\t\t\t\t\t\t11\n";             // the game was never started on this PC: only our lines, the game fills in the rest itself
    // one line per entry: name, tabs, value
    auto put = [&t](const char* key, int v) {
        const size_t len = strlen(key);
        for (size_t at = 0; at < t.size();) {
            size_t end = t.find('\n', at); if (end == std::string::npos) end = t.size();
            if (!t.compare(at, len, key) && (t[at + len] == '\t' || t[at + len] == ' ')) { size_t a = at + len; while (a < end && (t[a] == '\t' || t[a] == ' ')) ++a; size_t b = a; while (b < end && t[b] != '\r') ++b; t.replace(a, b - a, std::to_string(v)); return; }
            at = end + 1;
        }
        if (!t.empty() && t.back() != '\n') t += '\n'; t += key; t += "\t\t\t\t"; t += std::to_string(v); t += '\n';
    };
    wchar_t ini[MAX_PATH]; swprintf_s(ini, L"%s\\legoswvr.ini", data_dir());
    // the game draws at its window's size: a share of the headset's own eye picture (last session's), DLSS fills in the rest. Never taller than the screen.
    const int ew = GetPrivateProfileIntW(L"Window", L"headset_width", 2284, ini), eh = GetPrivateProfileIntW(L"Window", L"headset_height", 2448, ini);
    // rendering resolution = screen resolution x the DLSS preset's share
    wchar_t pc[32]; GetPrivateProfileStringW(L"VR", L"headset_picture", L"100", pc, 32, ini); double out = _wtof(pc) / 100; if (out < .5 || out > 1.5) out = 1;
    double share = out * render_share(GetPrivateProfileIntW(L"VR", L"render_resolution", 2, ini));
    const int sh = GetSystemMetrics(SM_CYSCREEN) * 97 / 100, sw = GetSystemMetrics(SM_CXSCREEN); bool big = eh * share > sh || ew * share > sw;
    if (big && GetPrivateProfileIntW(L"Window", L"big_window_try", 0, ini)) { WritePrivateProfileStringW(L"Window", L"big_window_try", nullptr, ini); WritePrivateProfileStringW(L"Window", L"big_window_failed", L"1", ini); }
    g_bigFailed = big && GetPrivateProfileIntW(L"Window", L"big_window_failed", 0, ini);
    if (!o_reg || g_bigFailed || !GetPrivateProfileIntW(L"Window", L"big_window", 1, ini)) big = false;
    g_bigWindow = o_reg && !g_bigFailed && GetPrivateProfileIntW(L"Window", L"big_window", 1, ini);   // the size may also change while the game runs
    if (big) { WritePrivateProfileStringW(L"Window", L"big_window_try", L"1", ini); }
    else if (eh * share > sh) share = double(sh) / eh; if (!big && ew * share > sw) share = double(sw) / ew;
    int w = int(ew * share), h = int(eh * share); w = GetPrivateProfileIntW(L"Window", L"width", w, ini) & ~7; h = GetPrivateProfileIntW(L"Window", L"height", h, ini) & ~7;
    put("ScreenWidth", w); put("ScreenHeight", h); put("WindowWidth", w); put("WindowHeight", h); put("WindowLeft", 0); put("WindowTop", 0); put("Windowed", 1); put("BorderlessWindow", 0); put("FullscreenWindow", 0);
    put("HDREnabled", 0); put("VerticalSyncMode", 0); put("TemporalAAEnabled", 1); put("MotionBlurEnabled", 0); put("SpeedBlurEnabled", 0); put("DoFEnabled", 0); put("LensFilterEnabled", 0);
    if (const int m = GetPrivateProfileIntW(L"VR", L"d3d_threads", -1, ini); m >= 0) put("ForceMultithreadedD3D", m ? 1 : 0);   // test: the game records its draws on several threads
    if (fresh) { put("ShaderQuality", 2); put("ShadowQuality", 3); put("SSAOQuality", 4); put("ScreenSpaceReflectionsQuality", 5); put("SubtitlesEnabled", 1); }
    f = o_cw(g_cfg, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); if (f == INVALID_HANDLE_VALUE) { g_cfg[0] = 0; return; }
    DWORD n = 0; WriteFile(f, t.data(), DWORD(t.size()), &n, nullptr); CloseHandle(f);
}
// Every way the game asks for the file: it looks whether it exists before it opens it, and writes its own full-screen defaults when it does not.
char g_asked[160]{};
const wchar_t* swap_cfg(const wchar_t* p, const char* how) {
    const size_t n = p ? wcslen(p) : 0; if (n < 12 || _wcsicmp(p + n - 12, L"PCCONFIG.TXT") || !_wcsicmp(p, g_cfg)) return p;
    if (const size_t k = strlen(g_asked); k < sizeof g_asked - 12) snprintf(g_asked + k, sizeof g_asked - k, " %s", how);
    static bool made = false; if (!made && !g_cfgBusy.exchange(true)) { made = true; make_cfg(p); g_cfgBusy = false; }
    return g_cfg[0] ? g_cfg : p;
}
bool cfg_name(LPCSTR p, wchar_t (&w)[MAX_PATH]) { const size_t n = p ? strlen(p) : 0; return n >= 12 && !_stricmp(p + n - 12, "PCCONFIG.TXT") && MultiByteToWideChar(CP_ACP, 0, p, -1, w, MAX_PATH); }
HANDLE WINAPI h_cw(LPCWSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t) { return o_cw(swap_cfg(p, a & GENERIC_WRITE ? "write" : "read"), a, s, sa, d, f, t); }
HANDLE WINAPI h_ca(LPCSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t) { wchar_t w[MAX_PATH]; return cfg_name(p, w) ? h_cw(w, a, s, sa, d, f, t) : o_ca(p, a, s, sa, d, f, t); }
DWORD (WINAPI* o_gw)(LPCWSTR) = nullptr; DWORD (WINAPI* o_ga)(LPCSTR) = nullptr;
BOOL (WINAPI* o_xw)(LPCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID) = nullptr; BOOL (WINAPI* o_xa)(LPCSTR, GET_FILEEX_INFO_LEVELS, LPVOID) = nullptr;
HANDLE (WINAPI* o_fw)(LPCWSTR, LPWIN32_FIND_DATAW) = nullptr; HANDLE (WINAPI* o_fa)(LPCSTR, LPWIN32_FIND_DATAA) = nullptr;
DWORD WINAPI h_gw(LPCWSTR p) { return o_gw(swap_cfg(p, "attr")); }
DWORD WINAPI h_ga(LPCSTR p) { wchar_t w[MAX_PATH]; return cfg_name(p, w) ? h_gw(w) : o_ga(p); }
BOOL WINAPI h_xw(LPCWSTR p, GET_FILEEX_INFO_LEVELS l, LPVOID o) { return o_xw(swap_cfg(p, "attrex"), l, o); }
BOOL WINAPI h_xa(LPCSTR p, GET_FILEEX_INFO_LEVELS l, LPVOID o) { wchar_t w[MAX_PATH]; return cfg_name(p, w) ? h_xw(w, l, o) : o_xa(p, l, o); }
HANDLE WINAPI h_fw(LPCWSTR p, LPWIN32_FIND_DATAW d) { return o_fw(swap_cfg(p, "find"), d); }
HANDLE WINAPI h_fa(LPCSTR p, LPWIN32_FIND_DATAA d) { wchar_t w[MAX_PATH]; if (!cfg_name(p, w)) return o_fa(p, d); const wchar_t* q = swap_cfg(w, "findA"); char a[MAX_PATH]; return WideCharToMultiByte(CP_ACP, 0, q, -1, a, MAX_PATH, nullptr, nullptr) ? o_fa(a, d) : o_fa(p, d); }
template <class F> void hook(HMODULE m, const char* name, F mine, F* orig) { void* t = m ? reinterpret_cast<void*>(GetProcAddress(m, name)) : nullptr; if (t && MH_CreateHook(t, reinterpret_cast<void*>(mine), reinterpret_cast<void**>(orig)) == MH_OK) MH_EnableHook(t); }
}  // namespace

void private_config() {
    // real pixels: without this a scaled desktop (150 %) limits the picture to 1440 lines and blurs it
    if (HMODULE u = GetModuleHandleW(L"user32.dll")) if (auto f = reinterpret_cast<BOOL(WINAPI*)(HANDLE)>(GetProcAddress(u, "SetProcessDpiAwarenessContext"))) f(reinterpret_cast<HANDLE>(-4));
    swprintf_s(g_cfg, L"%s\\PCCONFIG.TXT", data_dir());
    HMODULE m = GetModuleHandleW(L"kernelbase.dll"), u32 = GetModuleHandleW(L"user32.dll");
    const MH_STATUS i = MH_Initialize(); if ((i != MH_OK && i != MH_ERROR_ALREADY_INITIALIZED) || !m) return;
    hook(u32, "RegisterClassExA", &h_reg, &o_reg);
    hook(m, "CreateFileW", &h_cw, &o_cw); if (!o_cw) return; hook(m, "CreateFileA", &h_ca, &o_ca);
    hook(m, "GetFileAttributesW", &h_gw, &o_gw); if (o_gw) hook(m, "GetFileAttributesA", &h_ga, &o_ga); hook(m, "GetFileAttributesExW", &h_xw, &o_xw); if (o_xw) hook(m, "GetFileAttributesExA", &h_xa, &o_xa);
    hook(m, "FindFirstFileW", &h_fw, &o_fw); hook(m, "FindFirstFileA", &h_fa, &o_fa);
}

double render_share(int mode) { static const double s[] = {1, 1 / 1.5, 1 / 1.724, .5, 1 / 3.}; return s[mode < 0 || mode > 4 ? 2 : mode]; }   // DLAA, Quality, Balanced, Performance, Ultra Performance
bool big_window_failed() { return g_bigFailed; }

const wchar_t* data_dir() {
    if (g_data[0]) return g_data;
    wchar_t exe[MAX_PATH]{}, ini[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (wchar_t* e = wcsrchr(exe, L'\\')) e[1] = 0;
    swprintf_s(ini, L"%slegoswvr\\launch.ini", exe);
    GetPrivateProfileStringW(L"LEGOSWVR", L"DataDir", L"", g_data, MAX_PATH, ini);
    if (!g_data[0] || g_data[1] != L':') swprintf_s(g_data, L"%slegoswvr", exe);
    CreateDirectoryW(g_data, nullptr);
    return g_data;
}

// Runs from DllMain (before the game's first line of code), so the game never sees its real save folder in a test run.
void redirect_saves() {
    if (!GetEnvironmentVariableW(L"LEGOSWVR_USERDATA", g_user, MAX_PATH) || g_user[1] != L':') return;
    WideCharToMultiByte(CP_ACP, 0, g_user, -1, g_userA, MAX_PATH, nullptr, nullptr);
    HMODULE m = GetModuleHandleW(L"shell32.dll");
    void* w = m ? reinterpret_cast<void*>(GetProcAddress(m, "SHGetFolderPathW")) : nullptr;
    void* a = m ? reinterpret_cast<void*>(GetProcAddress(m, "SHGetFolderPathA")) : nullptr;
    const MH_STATUS i = MH_Initialize();
    const bool ready = i == MH_OK || i == MH_ERROR_ALREADY_INITIALIZED;
    const bool okW = ready && w && MH_CreateHook(w, reinterpret_cast<void*>(&h_w), reinterpret_cast<void**>(&o_w)) == MH_OK && MH_EnableHook(w) == MH_OK;
    const bool okA = ready && a && MH_CreateHook(a, reinterpret_cast<void*>(&h_a), reinterpret_cast<void**>(&o_a)) == MH_OK && MH_EnableHook(a) == MH_OK;
    // A test run must never touch the real saves: no hook = no game.
    if (!okW || !okA) { OutputDebugStringA("legoswvr: save redirect failed, stopping the test run"); TerminateProcess(GetCurrentProcess(), 77); }
    snprintf(g_status, sizeof g_status, "saves: test copy in %s", g_userA);
}

const char* redirect_status() {
    static char b[760];
    snprintf(b, sizeof b, "%s (folder asked for %u times); settings file: %s, asked for by%s; window %s", g_status, g_hits.load(), g_cfg[0] ? "private copy" : "the player's own", g_asked, g_bigWindow ? (g_gameProc ? "may be larger than the monitor" : "should be larger than the monitor, class NOT wrapped") : "fits the monitor");
    return b;
}
}  // namespace mod::paths
