#include "settings.hpp"
#include "paths.hpp"
#include "core/util/log.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace mod {
namespace {
constexpr int kMax = 160; int& count() { static int n = 0; return n; } Opt** all() { static Opt* a[kMax]; return a; }
std::atomic<ULONGLONG> g_dirty{0}; std::atomic<bool> g_loaded{false};
void path(wchar_t* o) { swprintf_s(o, MAX_PATH, L"%s\\legoswvr.ini", bvr::log::data_dir()); }
}
Opt::Opt(const char* k, float d, float l, float h, bool s) : key(k), def(d), lo(l), hi(h), save(s), v(d) { if (count() < kMax) all()[count()++] = this; }
void Opt::set(float x) { x = x < lo ? lo : x > hi ? hi : x; if (v.exchange(x) != x && save && g_loaded) g_dirty = GetTickCount64(); }
namespace opt {
Opt stereo{"stereo", 1, 0, 1}, head{"head", 1, 0, 1, false}, lean{"lean", 1, 0, 1}, level{"level", 1, 0, 1}, worldScale{"world_scale", 100, 20, 400}, eyeDist{"eye_distance", 100, 0, 200},
    camSide{"cam_side", 0, -300, 300}, camUp{"cam_up", 0, -300, 300}, camBack{"cam_back", 0, -300, 300}, floorStop{"floor_stop", 1, 0, 1}, floorGap{"floor_gap", 0, -20, 40}, headAim{"head_aim", 1, 0, 1}, aimDist{"reticle_distance", 400, 60, 2000}, cpuCores{"cpu_cores", 1, 0, 1}, cpuUnpin{"cpu_unpin", 1, 0, 1},
    panelWidth{"panel_width", 140, 60, 260}, panelDist{"panel_distance", 150, 60, 400}, screenDist{"screen_distance", 300, 100, 800}, screenWidth{"screen_width", 360, 120, 900},
    dlssOn{"dlss", 1, 0, 1}, dlssPreset{"dlss_preset", 0, 0, 13}, outPercent{"headset_picture", 100, 50, 150}, sharpTex{"sharp_textures", 2, 0, 2},
    hudDist{"hud_distance", 200, 60, 1000}, hudWidth{"hud_width", 270, 60, 1200}, hudUp{"hud_height", 0, -200, 200}, fxDark{"fx_dark_edges", 0, 0, 1}, fxGlow{"fx_glow", -1, -1, 1}, fxMirror{"fx_reflections", -1, -1, 1}, fxCorner{"fx_corner_shadows", -1, -1, 1}, fxEdge{"fx_shiny_edges", -1, -1, 1}, fxSoft{"fx_soft_smoke", -1, -1, 1}, fxWater{"fx_water", -1, -1, 1}, fxSharp{"fx_sharpen", -1, -1, 1}, fxExpo{"fx_auto_brightness", -1, -1, 1},
    hudFollow{"hud_follow", 0, 0, 1}, hudMarkers{"hud_markers", 1, 0, 1}, renderMode{"render_resolution", 2, 0, 4}, screen3d{"screen3d", 0, 0, 1}, screen3dDist{"screen3d_distance", 300, 100, 1000}, screen3dWidth{"screen3d_width", 430, 150, 1200}, cutScreen{"cutscene_screen", 0, 0, 1}, method{"view_method", 0, 0, 2}, rebuildLook{"rebuild_look", 2, 1, 3};
}
namespace settings {
void load() {
    wchar_t f[MAX_PATH]; path(f); int n = 0;
    for (int k = 0; k < count(); ++k) {
        Opt& o = *all()[k]; if (!o.save) continue; wchar_t key[64], b[64]; MultiByteToWideChar(CP_UTF8, 0, o.key, -1, key, 64);
        if (GetPrivateProfileStringW(L"VR", key, L"", b, 64, f) && *b) { o.set(float(_wtof(b))); ++n; }
    }
    g_loaded = true; BVR_LOG("[set] %d of %d choices read from the settings file", n, count());
}
void tick() {
    const ULONGLONG d = g_dirty; if (!d || GetTickCount64() - d < 1000) return; g_dirty = 0;
    wchar_t f[MAX_PATH]; path(f);
    for (int k = 0; k < count(); ++k) {     // only what differs from the default: a later better default reaches everyone else
        Opt& o = *all()[k]; if (!o.save) continue; wchar_t key[64], b[64]; MultiByteToWideChar(CP_UTF8, 0, o.key, -1, key, 64); swprintf_s(b, L"%g", o.f());
        WritePrivateProfileStringW(L"VR", key, o.f() == o.def ? nullptr : b, f);
    }
}
void note_headset(unsigned w, unsigned h) {              // for the next start: the size the game's own picture gets
    wchar_t f[MAX_PATH], b[16]; path(f); if (int(w) == int(GetPrivateProfileIntW(L"Window", L"headset_width", 0, f)) && int(h) == int(GetPrivateProfileIntW(L"Window", L"headset_height", 0, f))) return;
    swprintf_s(b, L"%u", w); WritePrivateProfileStringW(L"Window", L"headset_width", b, f); swprintf_s(b, L"%u", h); WritePrivateProfileStringW(L"Window", L"headset_height", b, f);
}
// The window may be taller than the monitor. Should a start with such a window ever fail before the first pictures, the next one keeps to the monitor.
void window_worked() { wchar_t f[MAX_PATH]; path(f); if (GetPrivateProfileIntW(L"Window", L"big_window_try", 0, f)) WritePrivateProfileStringW(L"Window", L"big_window_try", nullptr, f); }
void window_again() { wchar_t f[MAX_PATH]; path(f); WritePrivateProfileStringW(L"Window", L"big_window_failed", nullptr, f); }
void reset() { for (int k = 0; k < count(); ++k) all()[k]->set(all()[k]->def); }
bool command(const char* a) {
    char k[64]{}; float x = 0; if (!a || sscanf_s(a, "%63s %f", k, unsigned(sizeof k), &x) < 1) return true;
    for (int i = 0; i < count(); ++i) if (!strcmp(all()[i]->key, k)) { if (strchr(a, ' ')) all()[i]->set(x); BVR_LOG("[set] %s = %g", k, all()[i]->f()); return true; }
    BVR_LOG("[set] no such setting: %s", k); return true;
}
}
}
