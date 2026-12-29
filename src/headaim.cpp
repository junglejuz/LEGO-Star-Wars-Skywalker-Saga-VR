#include "headaim.hpp"
#include "core/util/log.h"
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
namespace mod::headaim {
namespace {
// "Third Person Camera Rotation" (class table 3B0FF30): +190 = the aim, a direction in the world. kStep = its step (stick, recoil, aim help); kYaw / kPitch = its own "RotateLookAtYaw / Pitch"
// (radians; kYaw also turns the figure); kFwd / kUp = the figure's forward / up as its step reads them. kFollow = the follow camera's step: +560 where it wants to stand, +590 where it stands, +6E0 its target.
constexpr uintptr_t kStep = 0xd60a10, kYaw = 0xd61850, kPitch = 0xd61670, kFwd = 0xd5e020, kUp = 0xd5e4d0, kFollow = 0x149ad80;
using StepFn = void (*)(uint8_t*, float*); using YawFn = void (*)(uint8_t*, float, const float*, const float*); using PitchFn = void (*)(uint8_t*, float, const float*); using VecFn = float* (*)(uint8_t*, float*); using FollowFn = void (*)(uint8_t*, void*, float);
StepFn o_step; FollowFn o_follow; YawFn f_yaw; PitchFn f_pitch; VecFn f_fwd, f_up;
std::mutex g_m; Core g; std::atomic<uint32_t> n_step{0}, n_turn{0}, n_blocked{0}, n_follow{0}; float g_signY = 1, g_signP = 1; std::atomic<int> s_log{0}; Core::Phase g_told = Core::Off; float g_left = 0;
std::atomic<bool> s_force{true}; std::atomic<uint32_t> n_written{0}; std::atomic<ULONGLONG> g_stepAt{0}; std::atomic<float> s_arm{100.f}, g_armWas{0}; std::atomic<uint32_t> n_short{0}; bool g_toldAstray = false; ULONGLONG g_lineAt = 0; int g_lines = 400;
void turn(uint8_t* self, const Dir& want) {
    alignas(16) float fwd[4]{}, up[4]{}; f_fwd(self, fwd); f_up(self, up); ++n_turn;
    const Turned t = turn_to(reinterpret_cast<float*>(self + 0x190), want, fwd, up, g_signY, g_signP, s_force, [&](float a, const float* f, const float* u) { f_yaw(self, a, f, u); }, [&](float a, const float* x) { f_pitch(self, a, x); });
    n_blocked += t.refused; n_written += t.written; g_left = t.left;
}
void h_step(uint8_t* self, float* dt) {
    ++n_step; g_stepAt = GetTickCount64(); float a[3]; memcpy(a, self + 0x190, 12); o_step(self, dt); Dir want; bool go; { std::lock_guard<std::mutex> l(g_m); go = g.tick(self, a, reinterpret_cast<float*>(self + 0x190), GetTickCount64(), want); }
    if (!go) return;
    auto* v = reinterpret_cast<float*>(self + 0x190); static const void* who = nullptr; static uint32_t aim = 0; const bool first = who != self || aim != g.starts; who = self; aim = g.starts; const bool vehicle = self[0x2b1] != 0;
    const float was = lengthen(v, vehicle ? 0.f : s_arm.load()); if (!vehicle && s_arm > was + .01f) ++n_short;
    if (first) { g_armWas = was; static int left = 200; if (left > 0) { --left; BVR_LOG("[headaim] aim %u: the game's look-at point was %.1f m away%s", aim, was, vehicle ? " (vehicle: left alone)" : was < s_arm ? ", moved out" : ""); } }
    turn(self, want);
}
void h_follow(uint8_t* self, void* in, float dt) {
    ++n_follow; auto* place = reinterpret_cast<float*>(self + 0x560); auto* shown = reinterpret_cast<float*>(self + 0x590); auto* target = reinterpret_cast<float*>(self + 0x6e0);
    { std::lock_guard<std::mutex> l(g_m); g.follow_before(place, target, shown, dt, GetTickCount64()); }
    o_follow(self, in, dt); { std::lock_guard<std::mutex> l(g_m); g.follow_after(place, target); }
}
}  // namespace
bool install(uint8_t* b) {
    static const struct { uintptr_t at; uint8_t is[12]; } sig[] = {{kStep, {0x4C,0x8B,0xDC,0x55,0x57,0x49,0x8D,0x6B,0xC8,0x48,0x81,0xEC}}, {kYaw, {0x4C,0x8B,0xDC,0x53,0x55,0x41,0x57,0x48,0x81,0xEC,0xF0,0x00}}, {kPitch, {0x48,0x8B,0xC4,0x53,0x48,0x81,0xEC,0xA0,0x00,0x00,0x00,0x80}},
        {kFwd, {0x40,0x56,0x48,0x81,0xEC,0x80,0x00,0x00,0x00,0x80,0xB9,0xB0}}, {kUp, {0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x60,0x80,0xB9}}, {kFollow, {0x48,0x8B,0xC4,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}}};
    for (auto& s : sig) if (memcmp(b + s.at, s.is, 12)) { BVR_LOG("[headaim] NOT installed: other game version (%llX)", (unsigned long long)s.at); return false; }
    f_yaw = reinterpret_cast<YawFn>(b + kYaw); f_pitch = reinterpret_cast<PitchFn>(b + kPitch); f_fwd = reinterpret_cast<VecFn>(b + kFwd); f_up = reinterpret_cast<VecFn>(b + kUp);
    auto put = [&](uintptr_t at, void* mine, void** orig) { return MH_CreateHook(b + at, mine, orig) == MH_OK && MH_EnableHook(b + at) == MH_OK; };
    const bool one = put(kStep, reinterpret_cast<void*>(&h_step), reinterpret_cast<void**>(&o_step)), two = put(kFollow, reinterpret_cast<void*>(&h_follow), reinterpret_cast<void**>(&o_follow));
    BVR_LOG("[headaim] aim %s, follow camera %s", one ? "in" : "FAILED", two ? "in" : "FAILED"); return one && two;
}
Out frame(const float* m, const float head[3], bool allowed, bool level) {
    static ULONGLONG last = 0; const ULONGLONG t = GetTickCount64(); const float dt = last && t - last < 200 ? float(t - last) * .001f : .011f; last = t;
    std::lock_guard<std::mutex> l(g_m); Out o; o.on = g.frame(dir_of(m + 8), m + 12, head, allowed && o_step, level, dt, t); o.aiming = g.phase == Core::Aim; o.base = g.base; o.view = g.view; o.off = g.off; o.astray = g.astray;
    static const char* const names[] = {"off", "aiming", "going back", "last bit"}; constexpr float D = 57.2958f;
    if (g.phase != g_told) { BVR_LOG("[headaim] %s: eyes' base %.1f %.1f, look %.1f %.1f, game's camera %.1f %.1f, left over %.1f %.1f; steps %u, camera led %u", names[g.phase], g.base.yaw*D, g.base.pitch*D, g.view.yaw*D, g.view.pitch*D, g.camera.yaw*D, g.camera.pitch*D, g.rest.yaw*D, g.rest.pitch*D, n_step.load(), g.led); g_told = g.phase; }
    if (g.astray != g_toldAstray) { g_toldAstray = g.astray; BVR_LOG("[headaim] %s (%.1f degrees; look-at point was %.1f m away)", g.astray ? "the game aims BESIDE the look: reticle now on the game's own line" : "the game aims at the look again", g.beside*D, g_armWas.load()); }
    const bool slow = g.phase != Core::Off && g_lines > 0 && t - g_lineAt >= 200; if (slow) { --g_lines; g_lineAt = t; }   // five lines a second while aiming: enough to judge a run nobody watched
    if (slow || (s_log > 0 && g.phase != Core::Off)) { if (s_log > 0) --s_log; BVR_LOG("[headaim] %llu %s base %.2f %.2f look %.2f %.2f camera %.2f %.2f trim %.2f %.2f not reached %.2f at %.3f %.3f %.3f", t, names[g.phase], g.base.yaw*D, g.base.pitch*D, g.view.yaw*D, g.view.pitch*D, g.camera.yaw*D, g.camera.pitch*D, g.trim.yaw*D, g.trim.pitch*D, g_left*D, m[12], m[13], m[14]); }
    return o;
}
void line(char* b, size_t n) { std::lock_guard<std::mutex> l(g_m); snprintf(b, n, "aim steps %u, turned %u, refused %u, written %u, last step %.1f s ago; follow camera steps %u; aims %u, let go %u, led back %u, cuts %u; signs %.0f %.0f; trim %.1f %.1f; look-at point last %.1f m, moved out to %.0f (%u steps); beside the look %u times", n_step.load(), n_turn.load(), n_blocked.load(), n_written.load(), g_stepAt ? double(GetTickCount64() - g_stepAt) * .001 : -1., n_follow.load(), g.starts, g.backs, g.led, g.cuts, g_signY, g_signP, g.trim.yaw*57.2958f, g.trim.pitch*57.2958f, g_armWas.load(), s_arm.load(), n_short.load(), g.astrays); }
bool command(const char* c, const char* a) {
    if (!strcmp(c, "aimlog")) { s_log = a && *a ? atoi(a) : 600; return true; } std::lock_guard<std::mutex> l(g_m);
    if (!strcmp(c, "aimarm")) { s_arm = a && *a ? float(atof(a)) : 100.f; BVR_LOG("[headaim] look-at point at least %.0f m away (0 = as the game has it)", s_arm.load()); return true; }
    if (!strcmp(c, "aimtrimmax")) { const float x = a && *a ? float(atof(a)) : 8.f; g.trimMax = (x < 1 ? 1 : x > 25 ? 25 : x) / 57.2958f; return true; }
    if (!strcmp(c, "aimforce")) { s_force = !a || atoi(a) != 0; return true; }
    if (!strcmp(c, "aimlead")) { g.lead = !a || atoi(a) != 0; BVR_LOG("[headaim] camera led back %d", g.lead); return true; } if (!strcmp(c, "aimtrim")) { g.useTrim = !a || atoi(a) != 0; if (!g.useTrim) g.trim = {}; return true; }
    if (!strcmp(c, "aimback")) { g.backTime = a ? float(atof(a)) : .35f; if (g.backTime < .05f) g.backTime = .05f; if (g.backTime > 2) g.backTime = 2; return true; } return false;
}
}
