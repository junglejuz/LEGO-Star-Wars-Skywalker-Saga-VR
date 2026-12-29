#include "core/util/diagnostics.h"
#include "core/util/log.h"
#include "core/util/config.h"
#include "game/game_api.h"
#include "core/gfx/ctx_twin.h"   // CTXTWIN guard health (AKN MKR-11h: it failed silently for 11 days)

#include <windows.h>
#include <dxgi1_4.h>
#include <psapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "psapi.lib")

namespace bvr::diagnostics {
namespace {

std::mutex g_mutex;
std::string g_summary;
std::atomic<int> g_problems{0};
std::atomic<long long> g_shortestPeriod{0}, g_lastPeriod{0};
std::atomic<int> g_fovTenths{0};   // horizontal eye FOV x10 (deg)
std::atomic<bool> g_halfRateLogged{false}, g_cropLogged{false}, g_vramOverLogged{false};
HANDLE g_instanceMutex = nullptr;
std::atomic<bool> g_healthStarted{false};

std::wstring lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
    return s;
}

std::wstring exe_dir() {
    wchar_t p[MAX_PATH]{};
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring s = p;
    const auto slash = s.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : s.substr(0, slash);
}

std::wstring our_module_name() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&our_module_name), &self);
    wchar_t p[MAX_PATH]{};
    GetModuleFileNameW(self, p, MAX_PATH);
    std::wstring s = p;
    const auto slash = s.find_last_of(L"\\/");
    return lower(slash == std::wstring::npos ? s : s.substr(slash + 1));
}

DWORD reg_dword(HKEY root, const wchar_t* path, const wchar_t* value, DWORD fallback) {
    DWORD v = 0, size = sizeof(v);
    return RegGetValueW(root, path, value, RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS ? v : fallback;
}

// Module names that mean another tool is hooking rendering or input (framework Warnings sec. 2-3).
const wchar_t* kForeignModules[] = {
    L"reshade", L"specialk", L"rtsshooks", L"rtsshooks64", L"discordhook", L"discord_hook", L"graphics-hook", L"obs-",
    L"igo32", L"igo64", L"eaoverlay", L"overlay64", L"gameoverlayrenderer",   // Steam overlay: reported, usually harmless
    L"openxr_toolkit", L"xr_apilayer_novendor_toolkit", L"vectorxr", L"uevr", L"dxvk", L"framegen", L"dlssg_to_fsr3",
    L"vorpx", L"vireio", L"3dmigoto",
};

bool ignorable_foreign(const std::wstring& name) {
    return name.find(L"gameoverlayrenderer") != std::wstring::npos;   // Steam's own overlay: listed, not counted
}

void check_modules(std::ostringstream& ss, int& problems) {
    HMODULE mods[1024]{};
    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &needed)) return;
    const size_t n = (std::min)(size_t(needed / sizeof(HMODULE)), size_t(1024));
    const std::wstring self = our_module_name();
    for (size_t i = 0; i < n; ++i) {
        wchar_t name[MAX_PATH]{};
        if (!GetModuleBaseNameW(GetCurrentProcess(), mods[i], name, MAX_PATH)) continue;
        const std::wstring lo = lower(name);
        if (lo == self) continue;
        for (const wchar_t* f : kForeignModules) {
            if (lo.find(f) != std::wstring::npos) {
                if (ignorable_foreign(lo)) {
                    BVR_LOG("[SETUP] note: %ls loaded (Steam overlay - usually harmless)", name);
                } else {
                    ++problems;
                    char a[MAX_PATH]{};
                    WideCharToMultiByte(CP_UTF8, 0, name, -1, a, MAX_PATH, nullptr, nullptr);
                    ss << "another tool hooks the game: " << a << "; ";
                }
                break;
            }
        }
    }
}

// Other stand-in DLLs and .asi plugins next to the game program (players run ReShade / ASI loaders under the same names).
void check_game_folder(std::ostringstream& ss, int& problems) {
    static const wchar_t* kProxies[] = {L"dxgi.dll", L"d3d9.dll", L"d3d11.dll", L"d3d12.dll", L"dinput8.dll", L"version.dll",
                                        L"winmm.dll", L"xinput1_3.dll", L"xinput1_4.dll", L"xinput9_1_0.dll", L"opengl32.dll"};
    const std::wstring self = our_module_name();
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(exe_dir(), ec)) {
        if (!e.is_regular_file(ec)) continue;
        const std::wstring name = lower(e.path().filename().wstring());
        bool hit = e.path().extension() == L".asi" || name.find(L"reshade") != std::wstring::npos;
        for (const wchar_t* p : kProxies) hit = hit || name == p;
        if (!hit || name == self) continue;
        // A stand-in DLL in the game folder is ours (loader) or someone else's; listed so a report shows it.
        BVR_LOG("[SETUP] file in the game folder: %ls (stand-in DLL / plugin - ours or another mod's)", name.c_str());
        if (e.path().extension() == L".asi" || name.find(L"reshade") != std::wstring::npos) {
            ++problems;
            char a[MAX_PATH]{};
            WideCharToMultiByte(CP_UTF8, 0, name.c_str(), -1, a, MAX_PATH, nullptr, nullptr);
            ss << "plugin in the game folder: " << a << "; ";
        }
    }
}

// Installed twice: a second copy of the mod in the same process (named per process + app name).
void check_twice(std::ostringstream& ss, int& problems) {
    wchar_t name[128]{};
    swprintf_s(name, L"Local\\vrcore_%hs_%lu", bvr::game::hooks().app_name, GetCurrentProcessId());
    if (!g_instanceMutex) {
        g_instanceMutex = CreateMutexW(nullptr, FALSE, name);
        if (g_instanceMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            ++problems;
            ss << "the mod is loaded TWICE (two copies installed); ";
        }
    }
}

void check_xr_layers(std::ostringstream& ss, int& problems) {
    const HKEY roots[2] = {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER};
    for (HKEY root : roots) {
        HKEY hk{};
        if (RegOpenKeyExW(root, L"SOFTWARE\\Khronos\\OpenXR\\1\\ApiLayers\\Implicit", 0, KEY_READ, &hk) != ERROR_SUCCESS)
            continue;
        DWORD idx = 0, type = 0, val = 0;
        wchar_t name[512]{};
        DWORD nameLen = 512, valSz = sizeof(val);
        while (RegEnumValueW(hk, idx++, name, &nameLen, nullptr, &type, reinterpret_cast<LPBYTE>(&val), &valSz) == ERROR_SUCCESS) {
            const std::wstring lo = lower(name);
            const bool vd = lo.find(L"virtual desktop") != std::wstring::npos || lo.find(L"virtualdesktop") != std::wstring::npos ||
                            lo.find(L"vdxr") != std::wstring::npos;
            if (type == REG_DWORD && val == 0 && !vd) {
                BVR_LOG("[SETUP] OpenXR layer enabled on this PC: %ls (switched off for this game when the mod starts VR)", name);
                (void)ss; (void)problems;   // reported, not counted: LAYERSOFF keeps it out of the process
            }
            nameLen = 512; valSz = sizeof(val);
        }
        RegCloseKey(hk);
    }
}

void publish(int problems, const std::string& text, const char* when) {
    {
        std::lock_guard lock(g_mutex);
        g_summary = text;
    }
    g_problems.store(problems);
    if (problems > 0)
        BVR_LOG("===== SETUP CHECK (%s): %d problem(s): %s =====", when, problems, text.c_str());
    else
        BVR_LOG("[SETUP CHECK] (%s) clean", when);
}

struct SmokeItem { std::atomic<int> state{0}; char detail[160]{}; };   // 0 not reached, 1 ok, -1 failed
SmokeItem g_smoke[static_cast<int>(Smoke::Count)];
std::atomic<unsigned> g_smokeFrames{0};
std::atomic<int> g_smokeDone{0};   // 0 not reported, 1 CHECK reported (a later PASS still prints), 2 PASS reported
std::mutex g_smokeMu;

DWORD WINAPI health_thread(LPVOID) {
    const ULONGLONG start = GetTickCount64();
    Sleep(30000);
    std::string s;
    setup_check(s);   // again 30 s later: injectors that arrive late
    smoke_report("30 s after start");
    Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> a1;
        if (SUCCEEDED(factory->EnumAdapters1(0, &a1))) a1.As(&adapter);
    }
    for (;;) {
        Sleep(30000);
        const ULONGLONG up = (GetTickCount64() - start) / 1000;
        DXGI_QUERY_VIDEO_MEMORY_INFO vm{};
        const bool haveVm = adapter && SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &vm));
        PROCESS_MEMORY_COUNTERS_EX pm{};
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pm), sizeof(pm));
        const long long period = g_lastPeriod.load(), shortest = g_shortestPeriod.load();
        BVR_LOG("HEALTH: up %llus | video memory %llu / %llu MB budget | process %llu MB | headset period %.2f ms (shortest %.2f) | setup problems %d",
                up, haveVm ? vm.CurrentUsage >> 20 : 0ull, haveVm ? vm.Budget >> 20 : 0ull,
                static_cast<unsigned long long>(pm.PrivateUsage >> 20), period / 1e6, shortest / 1e6, g_problems.load());
        {   // CTXTWIN: counts every 30 s; a guard that breaks later raises the setup check (panel status) once
            char ct[256]; bvr::gfx::ctxtwin::status_line(ct, sizeof ct);
            BVR_LOG("HEALTH: %s", ct);
            static bool ctRaised = false;
            if (!ctRaised && bvr::gfx::ctxtwin::problem()) { ctRaised = true; std::string again; setup_check(again); }
        }
        if (haveVm && vm.Budget && vm.CurrentUsage > vm.Budget && !g_vramOverLogged.exchange(true))
            BVR_LOG("===== VIDEO MEMORY OVER BUDGET: %llu MB used, budget %llu MB - stutter likely; lower texture quality or "
                    "render size =====", vm.CurrentUsage >> 20, vm.Budget >> 20);
        Sleep(30000);
    }
}

} // namespace

void log_system() {
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> a;
        std::vector<std::pair<std::wstring, int>> seen;
        for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i, a.Reset()) {
            DXGI_ADAPTER_DESC1 d{};
            if (FAILED(a->GetDesc1(&d)) || (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
            // Virtual monitor drivers (Virtual Desktop, Meta, SudoMaker) show up as extra copies of the real card with their
            // own LUID: one line per distinct card + memory, with the copy count.
            const std::wstring key = std::wstring(d.Description) + L"|" + std::to_wstring(d.DedicatedVideoMemory);
            bool dup = false;
            for (auto& k : seen) if (k.first == key) { ++k.second; dup = true; }
            if (dup) continue;
            seen.emplace_back(key, 1);
            LARGE_INTEGER umd{};
            const bool haveDriver = SUCCEEDED(a->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd));
            BVR_LOG("SYSTEM: GPU %u %ls, %llu MB video memory%s, driver %u.%u.%u.%u", i, d.Description,
                    static_cast<unsigned long long>(d.DedicatedVideoMemory >> 20), sizeof(void*) == 4 ? " (32-bit view, capped)" : "",
                    haveDriver ? HIWORD(umd.HighPart) : 0, haveDriver ? LOWORD(umd.HighPart) : 0,
                    haveDriver ? HIWORD(umd.LowPart) : 0, haveDriver ? LOWORD(umd.LowPart) : 0);
        }
    }
    const DWORD hags = reg_dword(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers", L"HwSchMode", 0);
    const DWORD gameMode = reg_dword(HKEY_CURRENT_USER, L"Software\\Microsoft\\GameBar", L"AutoGameModeEnabled", 1);
    BVR_LOG("SYSTEM: hardware GPU scheduling %s | Windows Game Mode %s", hags == 2 ? "ON" : hags == 1 ? "off" : "unknown",
            gameMode ? "on" : "off");
}

int setup_check(std::string& summary) {
    int problems = 0;
    std::ostringstream ss;
    check_modules(ss, problems);
    check_game_folder(ss, problems);
    check_twice(ss, problems);
    check_xr_layers(ss, problems);
    if (g_halfRateLogged.load()) { ++problems; ss << "headset running at HALF RATE / motion smoothing; "; }
    if (g_cropLogged.load()) { ++problems; ss << "cropped headset view (under 75 deg wide); "; }
    if (const char* ct = bvr::gfx::ctxtwin::problem()) { ++problems; ss << ct << "; "; }
    summary = ss.str();
    static int runs = 0;
    publish(problems, summary, ++runs == 1 ? "start" : "later");
    return problems;
}

int problems() { return g_problems.load(); }
const std::string& summary() {
    static thread_local std::string copy;
    std::lock_guard lock(g_mutex);
    copy = g_summary;
    return copy;
}

void note_frame_period(long long periodNs) {
    if (periodNs <= 0 || periodNs >= 1000000000LL) return;   // SteamVR >= 1 s = unknown
    g_lastPeriod.store(periodNs, std::memory_order_relaxed);
    long long s = g_shortestPeriod.load(std::memory_order_relaxed);
    while ((s == 0 || periodNs < s) && !g_shortestPeriod.compare_exchange_weak(s, periodNs)) {}
    s = g_shortestPeriod.load(std::memory_order_relaxed);
    if (s > 0 && periodNs > s + s * 3 / 100 && periodNs > s * 17 / 10 && !g_halfRateLogged.exchange(true))
        BVR_LOG("===== SETUP: the headset asks for frames at %.2f ms (shortest seen %.2f ms) = HALF RATE: motion smoothing on "
                "(Virtual Desktop SSW / SteamVR Motion Smoothing), or the game fell behind =====", periodNs / 1e6, s / 1e6);
}

void note_eye_fov(float angleLeft, float angleRight) {
    const float deg = (angleRight - angleLeft) * 57.2957795f;
    if (!std::isfinite(deg) || deg <= 1.f) return;
    g_fovTenths.store(int(deg * 10.f), std::memory_order_relaxed);
    if (deg < 75.f && !g_cropLogged.exchange(true))
        BVR_LOG("===== SETUP: the headset view is only %.1f deg wide (cropped FOV setting in the headset app?) =====", deg);
}

void start_health() {
    if (g_healthStarted.exchange(true)) return;
    if (HANDLE t = CreateThread(nullptr, 0, health_thread, nullptr, 0, nullptr)) CloseHandle(t);
}

void user_mark(const char* note) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    BVR_LOG("========== USER MARK %02u:%02u:%02u %s ==========", st.wHour, st.wMinute, st.wSecond, note ? note : "");
}

std::string make_report_folder(const wchar_t* const* extraFiles, int extraCount) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t name[64]{};
    swprintf_s(name, L"report_%04u%02u%02u_%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    const std::filesystem::path base = log::data_dir();
    const std::filesystem::path dst = base / name;
    std::error_code ec;
    std::filesystem::create_directories(dst, ec);
    if (ec) return {};
    const std::wstring logName = bvr::game::hooks().log_name;
    const auto copy = [&](const std::filesystem::path& src) {
        std::error_code e;
        if (std::filesystem::exists(src, e))
            std::filesystem::copy_file(src, dst / src.filename(), std::filesystem::copy_options::overwrite_existing, e);
    };
    copy(base / (logName + L".log"));
    copy(base / (logName + L".prev.log"));
    for (int i = 0; i < extraCount && extraFiles; ++i)
        if (extraFiles[i]) copy(extraFiles[i]);
    char a[MAX_PATH * 2]{};
    WideCharToMultiByte(CP_UTF8, 0, dst.c_str(), -1, a, sizeof(a), nullptr, nullptr);
    BVR_LOG("[REPORT] report folder made: %s", a);
    return a;
}

void smoke_note(Smoke item, bool ok, const char* detail) {
    const int i = static_cast<int>(item);
    if (i < 0 || i >= static_cast<int>(Smoke::Count)) return;
    std::lock_guard<std::mutex> l(g_smokeMu);
    if (detail) strncpy_s(g_smoke[i].detail, detail, _TRUNCATE);
    g_smoke[i].state = ok ? 1 : -1;
}

void smoke_frame() {
    const unsigned n = g_smokeFrames.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n == 90) {
        char d[64];
        sprintf_s(d, "90 frames with pictures");
        smoke_note(Smoke::Frames, true, d);
        smoke_report("90 frames shown");
    }
}

void smoke_report(const char* when) {
    if (g_smokeDone.load() == 2) return;
    static const char* names[] = {"OpenXR", "session", "eye images", "frames"};
    std::string ok, bad;
    {
        std::lock_guard<std::mutex> l(g_smokeMu);
        for (int i = 0; i < static_cast<int>(Smoke::Count); ++i) {
            const int st = g_smoke[i].state.load();
            std::string part = std::string(names[i]) + (g_smoke[i].detail[0] ? std::string(" ") + g_smoke[i].detail : "");
            if (st == 1) ok += (ok.empty() ? "" : " | ") + part;
            else if (i == static_cast<int>(Smoke::Frames) && st == 0)
                bad += (bad.empty() ? "" : " | ") + std::string("frames: only ") + std::to_string(g_smokeFrames.load()) + " with pictures";
            else bad += (bad.empty() ? "" : " | ") + part + (st == 0 ? ": not reached" : "");
        }
    }
    // A CHECK is printed once; if the headset connects later (the core retries), the PASS still gets its own line.
    const int before = g_smokeDone.exchange(bad.empty() ? 2 : 1);
    if (before == 1 && !bad.empty()) return;
    bvr::config::note_known(L"VR");   // read by the stand-in DLL, not the core
    const std::string unknown = bvr::config::unknown_keys();
    if (bad.empty()) BVR_LOG("SMOKE TEST PASS (%s%s): %s", before == 1 ? "later, " : "", when, ok.c_str());
    else BVR_LOG("SMOKE TEST CHECK (%s): %s%s%s", when, bad.c_str(), ok.empty() ? "" : " || fine: ", ok.c_str());
    if (!unknown.empty() && before == 0) BVR_LOG("CONFIG: ini keys nothing reads (typo or old setting?): %s", unknown.c_str());
}

bool safe_mode() {
    static const bool on = [] {
        return bvr::config::get_int(L"SafeMode", 0) != 0;   // launcher ini, game section (tracked read)
    }();
    return on;
}

} // namespace bvr::diagnostics
