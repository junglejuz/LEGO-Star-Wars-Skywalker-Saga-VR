#include "vr_pad.hpp"
#include "core/input/xinput_bridge.h"
#include "core/util/log.h"
#include <windows.h>
#include <Xinput.h>
#include <MinHook.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace mod::vrpad {
namespace {
using GetState = DWORD(WINAPI*)(DWORD, XINPUT_STATE*); using GetCaps = DWORD(WINAPI*)(DWORD, DWORD, XINPUT_CAPABILITIES*);
GetState o_slot = nullptr, o_14 = nullptr; GetCaps o_caps13 = nullptr, o_caps14 = nullptr;
std::mutex g_m; uint64_t g_lastReal = 0; unsigned g_reads = 0, g_fromVr = 0;
constexpr WORD kSticks = XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB;
constexpr uint64_t kRealMs = 3000, kHoldBackMs = 180, kReplayMs = 100;
bool touched(const XINPUT_GAMEPAD& p) { return p.wButtons || p.bLeftTrigger > 30 || p.bRightTrigger > 30 || abs(p.sThumbLX) > 9000 || abs(p.sThumbLY) > 9000 || abs(p.sThumbRX) > 9000 || abs(p.sThumbRY) > 9000; }
// The VR controllers' pad. Not while a real pad is in use: Virtual Desktop turns the same controllers into one, and every press would count twice.
bool vr_pad(const XINPUT_GAMEPAD* real, XINPUT_GAMEPAD& out) {
    const uint64_t now = GetTickCount64(); if (real && touched(*real)) g_lastReal = now;
    bvr::input::Gamepad p{}; bool active = false; bvr::input::last_xr_pad(&p, &active);
    if (!active || (g_lastReal && now - g_lastReal < kRealMs)) return false;
    static_assert(sizeof p == sizeof out); memcpy(&out, &p, sizeof out); return true;
}
// One stick click on its own reaches the game a little late: two together open the panel, and the first of the two must not count.
WORD stick_clicks(WORD now_down, bool chord, uint64_t now) {
    static WORD held = 0, replay = 0; static uint64_t since = 0, until = 0; static bool latched = false;
    if (chord) { latched = true; held = replay = 0; return 0; }
    if (latched) { if (!now_down) latched = false; return 0; }
    if (now_down != held) { if (!now_down && now - since < kHoldBackMs) { replay = held; until = now + kReplayMs; } held = now_down; since = now; }
    if (now_down && now - since >= kHoldBackMs) return now_down;
    return now < until ? replay : WORD(0);
}
thread_local bool t_game = false;   // xinput1_3 asks xinput1_4 inside: our own VR pad came back as a "real" one (S12)
DWORD WINAPI h_slot(DWORD i, XINPUT_STATE* s) {   // the game's own read
    t_game = true; const DWORD r = o_slot(i, s); t_game = false; if (i || !s) return r;
    std::lock_guard<std::mutex> l(g_m); ++g_reads;
    static DWORD packet = 1; static XINPUT_GAMEPAD last{};
    XINPUT_GAMEPAD out{}; if (r == ERROR_SUCCESS) out = s->Gamepad;
    XINPUT_GAMEPAD v{}; const bool vr = vr_pad(r == ERROR_SUCCESS ? &s->Gamepad : nullptr, v);
    const WORD clicks = stick_clicks(vr ? WORD(v.wButtons & kSticks) : WORD(0), vr && bvr::input::xr_chord_held(), GetTickCount64());
    if (vr) { v.wButtons = WORD((v.wButtons & ~kSticks) | clicks); if (bvr::input::game_pad_blocked()) v = {}; if (touched(v)) { out = v; ++g_fromVr; } }
    // without any pad: a quiet one, or the game shows "controller lost" while the panel is open
    if (memcmp(&out, &last, sizeof out)) { ++packet; last = out; }
    s->Gamepad = out; s->dwPacketNumber = packet; return ERROR_SUCCESS;
}
// The game asks once, before we are here, whether a pad exists, and again only when Windows reports a device change (257df0, message 0x219, 7: forgets the answer).
// So: VR controllers live, but the game does not read a pad -> tell it to look again.
void wake_game() {
    static uint64_t next = 0; static unsigned seen = 0; static int told = 0; const uint64_t now = GetTickCount64();
    if (now < next) return; next = now + 3000;
    bool active = false; bvr::input::Gamepad p{}; bvr::input::last_xr_pad(&p, &active);
    if (active && g_reads == seen && told < 20) {
        HWND w = nullptr; EnumWindows([](HWND h, LPARAM out) -> BOOL { DWORD pid = 0; GetWindowThreadProcessId(h, &pid); if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE; char c[64]{}; GetClassNameA(h, c, 63); if (!strcmp(c, "ConsoleWindowClass")) return TRUE; *reinterpret_cast<HWND*>(out) = h; return FALSE; }, LPARAM(&w));
        if (w) { ++told; PostMessageA(w, WM_DEVICECHANGE, 7, 0); BVR_LOG("vrpad: VR controllers are on but the game reads no pad - asked it to look again (%d)", told); }
    }
    seen = g_reads;
}
DWORD WINAPI h_14(DWORD i, XINPUT_STATE* s) {     // the panel's read
    const DWORD r = o_14(i, s); if (i || !s || t_game) return r;
    std::lock_guard<std::mutex> l(g_m); wake_game(); XINPUT_GAMEPAD v{};
    if (!vr_pad(r == ERROR_SUCCESS ? &s->Gamepad : nullptr, v)) return r;
    if (bvr::input::xr_chord_held()) v.wButtons |= kSticks;
    if (r != ERROR_SUCCESS) { memset(s, 0, sizeof *s); s->Gamepad = v; s->dwPacketNumber = DWORD(GetTickCount64()); } else if (touched(v)) s->Gamepad = v;
    return ERROR_SUCCESS;
}
DWORD caps(DWORD r, DWORD i, XINPUT_CAPABILITIES* c) {
    if (r == ERROR_SUCCESS || i || !c) return r;
    memset(c, 0, sizeof *c); c->Type = XINPUT_DEVTYPE_GAMEPAD; c->SubType = XINPUT_DEVSUBTYPE_GAMEPAD; c->Gamepad = {0xF3FF, 255, 255, 32767, 32767, 32767, 32767}; return ERROR_SUCCESS;
}
DWORD WINAPI h_caps13(DWORD i, DWORD f, XINPUT_CAPABILITIES* c) { return caps(o_caps13(i, f, c), i, c); }
DWORD WINAPI h_caps14(DWORD i, DWORD f, XINPUT_CAPABILITIES* c) { return caps(o_caps14(i, f, c), i, c); }
template <class F> bool hook(HMODULE m, const char* n, F mine, F* orig) { void* t = m ? reinterpret_cast<void*>(GetProcAddress(m, n)) : nullptr; return t && MH_CreateHook(t, reinterpret_cast<void*>(mine), reinterpret_cast<void**>(orig)) == MH_OK && MH_EnableHook(t) == MH_OK; }
}  // namespace
void install(void** slot) {
    bvr::input::set_pad_profile(bvr::input::PadProfile::Infinite);   // plain Xbox layout: A B X Y as printed, grips = LB RB, left thumb rest + right stick = D-pad
    HMODULE m13 = GetModuleHandleW(L"xinput1_3.dll"), m14 = LoadLibraryW(L"xinput1_4.dll");
    // the slot must hold the game's XInputGetState (ordinal 2) or nothing is touched
    void* want = m13 ? reinterpret_cast<void*>(GetProcAddress(m13, "XInputGetState")) : nullptr;
    if (!want || *slot != want) { BVR_LOG("vrpad: the game's pad read is not where it should be (%p, expected %p) - VR controllers off", *slot, want); return; }
    const bool a = hook(m14, "XInputGetState", &h_14, &o_14), b = hook(m14, "XInputGetCapabilities", &h_caps14, &o_caps14), c = hook(m13, "XInputGetCapabilities", &h_caps13, &o_caps13);
    DWORD old = 0; if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return;
    o_slot = reinterpret_cast<GetState>(*slot); *slot = reinterpret_cast<void*>(&h_slot); VirtualProtect(slot, sizeof(void*), old, &old);
    BVR_LOG("vrpad: VR controllers reach the game as an Xbox pad (panel read %d, capabilities %d %d)", a, b, c);
}
const char* status() { static char b[120]; snprintf(b, sizeof b, "pad reads %u, from the VR controllers %u, real pad last used %llu ms ago", g_reads, g_fromVr, g_lastReal ? GetTickCount64() - g_lastReal : 0ull); return b; }
}  // namespace mod::vrpad
