// Native stereo: one game step, one pose, both eyes drawn by the game's own renderer.
//   game thread   build a view (12B6D0): the view's camera is turned by the head (one camera covering both eyes, for the visibility test),
//                 and each eye's own matrices are computed by the game's own functions and kept with the finished view record.
//   render thread draw all views (1185D0): run twice; before each pass the record gets that eye's matrices.
// Addresses and layouts: PLAN.md "Engine facts" (exe 1.0.0.21999217 only; the bytes are checked before anything is hooked).
#include "stereo.hpp"
#include "cpu_cores.hpp"
#include "settings.hpp"
#include "history.hpp"
#include "lights.hpp"
#include "floor.hpp"
#include "headaim.hpp"
#include "reticle.hpp"
#include "sharptex.hpp"
#include "paths.hpp"
#include "dlss.hpp"
#include "osr.hpp"
#include "recorder.hpp"
#include "core/gfx/ctx_twin.h"
#include "markers.hpp"
#include "panel_theme.hpp"
#include "panel.hpp"
#include "core/gfx/blit.h"
#include "core/gfx/gfx_hud.h"
#include "core/gfx/frame_inspector.h"
#include "core/hooks/d3d11_hook.h"
#include "core/rebuild/recon.h"
#include "core/util/log.h"
#include "core/vr/openxr_runtime.h"
#include <MinHook.h>
#include <windows.h>
#include <d3d11.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <intrin.h>
#include <mutex>
#include <string>

namespace vr = bvr::vr;
namespace mod::stereo {
namespace {
uint8_t* g_base = nullptr;
template <class T> T& at(uintptr_t rva) { return *reinterpret_cast<T*>(g_base + rva); }
template <class T> T& fld(void* p, size_t o) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(p) + o); }

// ---- live switches
std::atomic<bool> s_same{false}, s_twice{true}, s_prev{true}, s_hudLift{true}, s_hudEye{true}, s_hudAlpha{true}, s_second{true}; // test switches (the player's choices are in settings.cpp)
std::atomic<int> s_only{-1};                 // -1 = both eyes, 0 / 1 = draw only that eye (shown to both)
constexpr float kUnitsPerMetre = 1.f;
float scale() { return kUnitsPerMetre * opt::worldScale.f() * .01f; }
float ipd() { return opt::eyeDist.f() * .01f; }
std::atomic<bool> s_recentre{true};
std::atomic<int> s_viewlog{0}, s_cpuDirty{1};

// The logo and title cards at the start are flat pictures the game shows through a moving camera. Drawn through two eye lenses they cannot be fused (headset run H1),
// so nothing is split into two eyes before the first real 3D scene: one the game smooths over time (the cards never are).
std::atomic<int> s_cards{1};                 // flatcards 0 = as before, 1 = until the first real scene, 2 = judge all the time
std::atomic<bool> g_world{false}; std::atomic<uint32_t> n_refused{0};
bool split_allowed() { return !s_cards || g_world; }
void judge(bool smoothed, uint32_t draws, bool split) {   // render thread, once per drawn frame that has a moving camera
    static uint32_t most = 0; static int miss = 0; static float ms = 0; static ULONGLONG last = 0; const ULONGLONG t = GetTickCount64(); const float dt = last ? float(t - last) : 0; last = t;
    if (!split) { ms += dt < 100 ? dt : 100; if (draws > most) most = draws; }
    const bool real = smoothed || (!split && ms > 20000);   // 20 s: way out if the game's smoothing is switched off
    if (real) { miss = 0; if (!g_world.exchange(true)) { BVR_LOG("[stereo] CARDS: real 3D scene found (%s, %u drawings); flat before it: %.1f s, at most %u drawings", smoothed ? "smoothed" : "time is up", draws, ms / 1000, most); ms = 0; most = 0; } }
    else if (g_world && s_cards == 2 && ++miss >= 10) { miss = 0; g_world = false; BVR_LOG("[stereo] CARDS: no real 3D scene any more (%u drawings), flat screen", draws); }
}

// ---- small matrix kit: row vectors, rows right / up / forward / position, left-handed
struct V3 { float x, y, z; };
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 norm(V3 a) { const float l = sqrtf(dot(a, a)); return l > 1e-6f ? a * (1.f / l) : a; }
struct Rot { V3 r, u, f; };                  // three axes, each given in the parent's frame
V3 out(const Rot& p, V3 v) { return p.r * v.x + p.u * v.y + p.f * v.z; }
Rot mul(const Rot& child, const Rot& parent) { return {out(parent, child.r), out(parent, child.u), out(parent, child.f)}; }
// headset pose (right-handed, forward -Z) -> our left-handed axes
Rot from_quat(const vr::HeadPose& h) {
    const float x = h.qx, y = h.qy, z = h.qz, w = h.qw;
    const V3 X{1 - 2*(y*y + z*z), 2*(x*y + z*w), 2*(x*z - y*w)}, Y{2*(x*y - z*w), 1 - 2*(x*x + z*z), 2*(y*z + x*w)}, Z{2*(x*z + y*w), 2*(y*z - x*w), 1 - 2*(x*x + y*y)};
    return {{X.x, X.y, -X.z}, {Y.x, Y.y, -Y.z}, {-Z.x, -Z.y, Z.z}};
}
Rot yaw_only(const Rot& a) {
    V3 f{a.f.x, 0, a.f.z}; if (dot(f, f) < 1e-4f) f = {a.u.x * (a.f.y > 0 ? -1.f : 1.f), 0, a.u.z * (a.f.y > 0 ? -1.f : 1.f)};
    f = norm(f); const V3 u{0, 1, 0}; return {cross(u, f), u, f};
}
V3 in(const Rot& p, V3 v) { return {dot(v, p.r), dot(v, p.u), dot(v, p.f)}; }

// ---- game functions
constexpr uintptr_t gFrameNo = 0x5b64bc4, gPassNo = 0x5adb948; std::atomic<int> s_passFrame{0}, s_passNo{0}; uint32_t g_draws[2]{};
constexpr uintptr_t kBuild = 0x12b6d0, kApply = 0x1209a0, kStore = 0x129b90, kRecord = 0x125450, kDraw = 0x1185d0, kSnap = 0x176880, kCorner = 0x11d4f0, kMul = 0x36162d0, kView = 0x118db0, kRandom = 0x3613380, kEnd = 0x165930, kKept = 0x116f90;
constexpr uintptr_t gCamera = 0x5b651e0, gMgr = 0x5228cd0, gAlloc = 0x5f80c68, gSecond = 0x5adb94c, gCount = 0x5b64bd0, gViews = 0x5b64ce0;
constexpr size_t kCamBytes = 0x3f0, kMgrBytes = 0x380, kSnapBytes = 0x940;
using BuildFn = void* (*)(void*, uint8_t, uint8_t); using ApplyFn = void (*)(void**); using StoreFn = uint64_t (*)(void*, void*);
using RecordFn = void* (*)(void*, int, int); using DrawFn = void (*)(int); using RandomFn = float (*)(uint32_t*); using EndFn = void (*)(void*); using KeptFn = void (*)(void*); using ViewFn = void (*)(void*, void*); using SnapFn = void* (*)(void*, void*);
using CornerFn = void (*)(void*, float, float, float*, float*); using MulFn = float* (*)(const float*, float*, const float*);
BuildFn o_build; ApplyFn o_apply; StoreFn o_store; RecordFn o_record; DrawFn o_draw; ViewFn o_view; RandomFn o_random; EndFn o_end; KeptFn o_kept;

struct alignas(16) Bytes { uint8_t b[0x400]; };
struct alignas(16) EyeState { Bytes cam; void* snap[4]; };
// what the previous frame of this view looked like, per eye (matrices from that eye's own snapshot)
struct Prev { bool ok; uint32_t frame; float vp[16], proj[16], m7b0[16], m830[16], m870[16], view[16], inv[16], m7f0[16], pos[4]; };
struct Hist { void* view; Prev e[2]; };
Hist g_hist[8];
struct Pair { markers::Page page, aim; markers::Set marks; std::atomic<void*> rec{nullptr}; int only = -1; uint32_t serial = 0, gen = 0; lights::Fix lights; void* centre[4]; void* snap[2][4]; EyeCam cam[2]; alignas(16) uint8_t blob[2][0x600]; };
constexpr int kPairs = 128; Pair g_pairs[kPairs]; std::atomic<uint32_t> g_serial{0};
constexpr size_t kBlobAt = 0xd88, kBlobEnd = 0x1300;

// ---- game thread, valid while one main view is being built
struct Cur { void* view = nullptr; bool main = false, eyes = false; int only = -1; vr::StereoPose sp{}; Rot base{}; V3 at{}; headaim::Out aim; EyeState eye[2]; void* centre[4]; Bytes gameCam; void* cam = nullptr; } g_cur;
Rot g_ref{{1,0,0},{0,1,0},{0,0,1}}; V3 g_refPos{}; Rot g_roomRef{{1,0,0},{0,1,0},{0,0,1}}; V3 g_roomPos{};   // 3D screen: its eyes are measured from the seat itself, so nothing is taken off there
std::atomic<uint32_t> n_builds{0}, n_main{0}, n_pairs{0}, n_drawn2{0}, n_drawn1{0}, n_miss{0}, n_skip{0}, n_fault{0};
float g_lastFov = 0, g_lastAspect = 0;

char g_cpuLine[220] = "-"; int g_nudge = -1; uint32_t g_nudgeStep = 0;    // while our eye cameras are computed: an even sub-pixel pattern instead of the game's random one
float halton(uint32_t i, int b) { float f = 1, r = 0; while (i) { f /= b; r += f * (i % b); i /= b; } return r; }
float h_random(uint32_t* seed) { if (g_nudge < 0) return o_random(seed); const int k = g_nudge++ & 1; return halton((opt::method.i() > 0 ? g_nudgeStep >> 1 : g_nudgeStep) % 32 + 1, k ? 3 : 2); }
// A view that draws into a picture of its own (the hologram on a menu page, a screen in the world) is never the player's view. The game keeps five places for such a target
// and sorts its views by them (12cdc0); the view on the screen has none. Taken for the main one, the 512x512 hologram became the headset's picture and the menu was black (H8).
std::atomic<int> s_ownPics{1}; std::atomic<uint32_t> n_ownPic{0};
bool own_picture(void* view) {
    static constexpr size_t at_[5] = {0x2650, 0x25d0, 0x25e0, 0x2668, 0x2678}; int k = -1; for (int i = 0; i < 5; ++i) if (fld<void*>(view, at_[i])) { k = i; break; }
    if (k < 0) return false; static bool told[5]; if (!told[k]) { told[k] = true; BVR_LOG("[stereo] a 3D view with a picture of its own (mark %X): %s", unsigned(at_[k]), s_ownPics ? "left as the game draws it" : "treated as the player's view"); }
    ++n_ownPic; return s_ownPics != 0;
}
bool is_main_camera(void* cam) {
    if (!cam || fld<int>(cam, 0x3c0) == 1) return false;                 // flat (menu) view
    const float fov = fld<float>(cam, 0x3c4), n = fld<float>(cam, 0x3d8), f = fld<float>(cam, 0x3dc);
    const float* m = &fld<float>(cam, 0x30);
    if (m[12] == 0 && m[13] == 0 && m[14] == 0 && m[10] == 1.f && m[0] == 1.f) return false;   // HUD, menu and loading views: their own camera, never moved from zero
    return fov > 0.02f && fov < 2.8f && n > 0 && f > n * 50;
}
void set_lens(void* cam, float tl, float tr, float tu, float td) {       // tangents, all positive
    const float sx = 2.f / (tl + tr), sy = 2.f / (tu + td);
    fld<float>(cam, 0x3c4) = 2.f * atanf((tu + td) * .5f);
    fld<float>(cam, 0x3cc) = sx / sy;
    fld<float>(cam, 0x3d0) = -(tr - tl) / (tr + tl);                      // clip x = (x*sx + z*off) / z
    fld<float>(cam, 0x3d4) = -(tu - td) / (tu + td);
}
void set_world(void* cam, const Rot& r, V3 p) {
    float* m = &fld<float>(cam, 0x30);
    const float v[16] = {r.r.x, r.r.y, r.r.z, 0, r.u.x, r.u.y, r.u.z, 0, r.f.x, r.f.y, r.f.z, 0, p.x, p.y, p.z, 1};
    memcpy(m, v, sizeof v); memcpy(&fld<float>(cam, 0x70), v, sizeof v);   // +0x70: the copy the renderer inverts for its view (0x1209a0)
    ++fld<int>(cam, 0x20);
}
void tangents(const float a[4], float t[4]) { t[0] = -tanf(a[0]); t[1] = tanf(a[1]); t[2] = tanf(a[2]); t[3] = -tanf(a[3]); }
Rot head_rot(const vr::HeadPose& h) { return opt::head.on() ? mul(from_quat(h), Rot{in(g_ref, {1,0,0}), in(g_ref, {0,1,0}), in(g_ref, {0,0,1})}) : Rot{{1,0,0},{0,1,0},{0,0,1}}; }
V3 head_pos(const vr::HeadPose& h) { const V3 d{h.px - g_refPos.x, h.py - g_refPos.y, -h.pz - g_refPos.z}; return in(g_ref, d); }

floors::Limit g_floor; float g_headLift = 0, g_seatLift = 0, g_room = 0;                // how much the seat / the head is held up right now
std::atomic<bool> g_bars{false}; std::atomic<bool> s_aimTrue{false};       // cutscene bars; test: the reticle lies on the game camera's own line instead of the middle of the look
Rot rot_of(const headaim::Dir& d) { const float sy = sinf(d.yaw), cy = cosf(d.yaw), sp = sinf(d.pitch), cp = cosf(d.pitch); return {{cy, 0, -sy}, {-sy * sp, cp, -cy * sp}, {sy * cp, sp, cy * cp}}; }
// the view's camera -> one camera that sees everything either eye sees (visibility, detail levels, shadows)
void drive_centre(void* cam) {
    auto& c = g_cur; const float* m = &fld<float>(cam, 0x30);
    const Rot game{norm({m[0], m[1], m[2]}), norm({m[4], m[5], m[6]}), norm({m[8], m[9], m[10]})};
    if (vr::window_mode()) { g_ref = Rot{{1,0,0},{0,1,0},{0,0,1}}; g_refPos = V3{}; }
    else { if (s_recentre.exchange(false)) { g_roomRef = yaw_only(from_quat(c.sp.head)); g_roomPos = {c.sp.head.px, c.sp.head.py, -c.sp.head.pz}; } g_ref = g_roomRef; g_refPos = g_roomPos; }
    c.base = opt::level.on() ? yaw_only(game) : game; Rot stand = c.base;
    {   // head aiming: while the player aims, the eyes stand on a direction of their own and the game's aim follows the look
        const V3 hf = head_rot(c.sp.head).f; const float h[3] = {hf.x, hf.y, hf.z}; c.aim = headaim::frame(m, h, opt::headAim.on() && opt::stereo.on() && opt::head.on() && !vr::window_mode(), opt::level.on());   // no "not in cutscenes": the black-bar mark is on in every level (H10), and the game's aim step only runs while the player aims
        if (c.aim.on) { c.base = stand = rot_of(c.aim.base); }
        if (c.aim.off > 0) stand = rot_of({c.aim.base.yaw + headaim::wrap(c.aim.view.yaw - c.aim.base.yaw) * c.aim.off, c.aim.base.pitch + (c.aim.view.pitch - c.aim.base.pitch) * c.aim.off});   // "further back" goes back along the look
    }
    c.at = V3{m[12], m[13], m[14]} + out(stand, V3{opt::camSide.f(), opt::camUp.f(), -opt::camBack.f()} * .01f) * kUnitsPerMetre;
    // "further back" must not mean "further down" when the camera looks up from below
    if (opt::floorStop.on() && opt::camBack.f() > 0) { const float low = m[13] + out(stand, V3{opt::camSide.f(), opt::camUp.f(), 0}).y * .01f * kUnitsPerMetre; if (c.at.y < low) c.at.y = low; }
    float a[4], b[4]; tangents(c.sp.angles[0], a); tangents(c.sp.angles[1], b);
    float t[4]; for (int i = 0; i < 4; ++i) t[i] = (a[i] > b[i] ? a[i] : b[i]) + .01f;
    const Rot r = mul(head_rot(c.sp.head), c.base);
    const vr::HeadPose &l = c.sp.eyes[0], &q = c.sp.eyes[1];
    const float eyes = sqrtf((q.px-l.px)*(q.px-l.px) + (q.py-l.py)*(q.py-l.py) + (q.pz-l.pz)*(q.pz-l.pz)) * ipd();
    vr::HeadPose mid = l; mid.px = (l.px+q.px)*.5f; mid.py = (l.py+q.py)*.5f; mid.pz = (l.pz+q.pz)*.5f;
    V3 p = opt::lean.on() ? head_pos(mid) : V3{};
    {   // the floor: the seat is held up first (the HUD goes with it), then the head
        static ULONGLONG last = 0; const ULONGLONG now = GetTickCount64(); const float dt = last && now - last < 100 ? float(now - last) * .001f : .011f; last = now;
        float room = 0; for (int e2 = 0; e2 < 2; ++e2) { const Rot g = mul(head_rot(c.sp.eyes[e2]), c.base); const float d = floors::reach(fld<float>(cam, 0x3d8), g.f.y, g.r.y, g.u.y, e2 ? b : a); if (d > room) room = d; } room += .02f + opt::floorGap.f() * .01f; if (room < .03f) room = .03f; g_room = room;
        float y = 0; const bool k = opt::floorStop.on() && floors::known(y); g_floor.step(k, k ? y + room : m[13], dt);
        const V3 e = c.at + out(c.base, p) * scale(); const float cp[3] = {m[12], m[13], m[14]}, ep[3] = {e.x, e.y, e.z}; if (opt::floorStop.on()) floors::ask(cp, ep);
        g_seatLift = opt::floorStop.on() ? g_floor.lift(c.at.y) : 0; c.at.y += g_seatLift;
        float lowest = 1e30f; for (const auto& h : c.sp.eyes) { V3 q2 = head_pos(h); if (!opt::lean.on()) q2 = q2 + head_pos(mid) * -1.f; const float yy = (c.at + out(c.base, q2) * scale()).y; if (yy < lowest) lowest = yy; }
        g_headLift = opt::floorStop.on() ? g_floor.lift(lowest) : 0;
    }
    V3 w = c.at + out(c.base, p) * scale(); w.y += g_headLift; const float back = eyes * .5f / (t[0] < t[1] ? t[0] : t[1]);
    w = w + r.f * (-back * scale());
    set_world(cam, r, w); set_lens(cam, t[0], t[1], t[2], t[3]);
}
void eye_camera(int e, void* cam) {
    auto& c = g_cur; const int k = s_same ? 0 : e; float t[4]; tangents(c.sp.angles[k], t);
    const vr::HeadPose &l = c.sp.eyes[0], &q = c.sp.eyes[1]; vr::HeadPose h = c.sp.eyes[k];
    const vr::HeadPose mid{(l.px+q.px)*.5f, (l.py+q.py)*.5f, (l.pz+q.pz)*.5f, h.qx, h.qy, h.qz, h.qw};
    h.px = mid.px + (h.px - mid.px) * ipd(); h.py = mid.py + (h.py - mid.py) * ipd(); h.pz = mid.pz + (h.pz - mid.pz) * ipd();
    V3 p = head_pos(h); if (!opt::lean.on()) { const V3 m = head_pos(mid); p = p + m * -1.f; }
    V3 w = c.at + out(c.base, p) * scale(); w.y += g_headLift; set_world(cam, mul(head_rot(h), c.base), w); set_lens(cam, t[0], t[1], t[2], t[3]);
}

// The game puts black bars around its cutscenes. The bars are never drawn in VR, but the wish for them tells when a cutscene runs.
std::atomic<int> s_dbg{0};   // builddbg N: leave out one of our steps while a view is built (1 bars, 2 camera put back, 4 view camera put back, 8 eye cameras, 16 wide camera)
void note_bars(bool on) { if (g_bars.exchange(on) != on) BVR_LOG("[stereo] the game %s black bars (cutscene)", on ? "wants" : "no longer wants"); }

void* build_body(void* view, uint8_t dl, uint8_t b) {
    ++n_builds; auto& c = g_cur; c.view = view; c.main = c.eyes = false; c.cam = nullptr;
    alignas(16) uint8_t keep[kCamBytes]; memcpy(keep, &at<uint8_t>(gCamera), kCamBytes);
    // the game letterboxes the world to 16:9; its own "no bars" mark makes the world fill the whole eye picture
    uint8_t* look = nullptr; uint8_t was[2]{};
    if (opt::stereo.on() && vr::session_live() && fld<int>(view, 0x100) == 1) {
        void* src = fld<void*>(view, 0x118); if (!src) src = fld<void*>(view, 0x108);
        void* set = fld<void*>(view, 0x120); if (src && set && is_main_camera(fld<void*>(src, 0x18)) && !own_picture(view)) { look = static_cast<uint8_t*>(set); was[0] = look[0x54]; was[1] = look[0x64]; if (!(s_dbg & 1) && split_allowed()) { look[0x54] = 0; look[0x64] = 1; } note_bars(was[0] && !was[1]);
            static float told[5]{-1}; static int left = 60; const float f[5] = {fld<float>(set, 0x50), float(was[0]), fld<float>(set, 0x58), fld<float>(set, 0x5c), float(was[1])}; if (left > 0 && memcmp(told, f, sizeof f)) { --left; memcpy(told, f, sizeof f); BVR_LOG("[stereo] the view's frame: shape %.4f bars %.0f from %.4f size %.4f none %.0f", f[0], f[1], f[2], f[3], f[4]); } }
    }
    void* r = o_build(view, dl, b);
    if (look) { look[0x54] = was[0]; look[0x64] = was[1]; }
    if (c.main) {
        if (!(s_dbg & 2)) memcpy(&at<uint8_t>(gCamera), keep, kCamBytes);                   // the game's own logic never sees the head
        if (c.cam && !(s_dbg & 4)) memcpy(c.cam, c.gameCam.b, kCamBytes);
    }
    c.view = nullptr; return r;
}
// The headset's own re-centre (Meta button held) moves the room under us: take straight ahead again a moment later, also while a menu is up.
void follow_runtime_recentre() {
    static uint32_t seen = 0; static ULONGLONG at = 0; const uint32_t n = vr::runtime_recenter_count(); const ULONGLONG t = GetTickCount64(); if (n != seen) { seen = n; at = t + 200; }
    if (!at || t < at) return; vr::StereoPose p; if (!vr::get_stereo_pose(p)) return; at = 0; g_roomRef = yaw_only(from_quat(p.head)); g_roomPos = {p.head.px, p.head.py, -p.head.pz}; BVR_LOG("[stereo] the headset was re-centred: straight ahead taken again");
}
void* h_build(void* view, uint8_t dl, uint8_t b) {
    follow_runtime_recentre();
    if (s_cpuDirty.exchange(0)) {                                         // CPU cores: this is the thread the game nails to core 0
        char why[160]; const char* ok = prefer_cores(opt::cpuCores.on(), why, sizeof why);
        DWORD_PTR proc = 0, sys = 0; GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys);
        const DWORD_PTR was = SetThreadAffinityMask(GetCurrentThread(), opt::cpuUnpin.on() && proc ? proc : 1);
        snprintf(g_cpuLine, sizeof g_cpuLine, "%s: %s", why, ok);
        BVR_LOG("[cpu] preferred cores: %s (%s); the game's logic thread %s (was %llX)", why, ok, opt::cpuUnpin.on() ? "may use every core" : "stays on core 0", (unsigned long long)was);
    }
    return build_body(view, dl, b);
}
void h_apply(void** pcam) {
    auto& c = g_cur;
    if (c.view && reinterpret_cast<uint8_t*>(_ReturnAddress()) == g_base + 0x12c525) {
        void* cam = *pcam;
        if (s_viewlog > 0) {
            const float* v = &fld<float>(c.view, 0x34); const float* m = &fld<float>(cam, 0x30);
            BVR_LOG("[view] %p kind %d cam %p type %d fov %.4f f3c8 %.4f aspect %.4f off %.4f %.4f near %.3f far %.1f  port %.3g %.3g %.3g %.3g %.3g %.3g %.3g %.3g  own picture %d own %d %d  pos %.2f %.2f %.2f fwd %.3f %.3f %.3f right %.3f %.3f %.3f",
                    c.view, fld<int>(c.view, 0x100), cam, fld<int>(cam, 0x3c0), fld<float>(cam, 0x3c4), fld<float>(cam, 0x3c8), fld<float>(cam, 0x3cc), fld<float>(cam, 0x3d0), fld<float>(cam, 0x3d4), fld<float>(cam, 0x3d8), fld<float>(cam, 0x3dc),
                    v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], own_picture(c.view) ? 1 : 0, fld<uint8_t>(c.view, 0x132), fld<uint8_t>(c.view, 0x133), m[12], m[13], m[14], m[8], m[9], m[10], m[0], m[1], m[2]);
        }
        const bool live = opt::stereo.on() && is_main_camera(cam) && !own_picture(c.view) && vr::session_live(); if (live && !split_allowed()) ++n_refused;
        if (live && split_allowed() && vr::get_stereo_pose(c.sp)) {
            memcpy(c.gameCam.b, cam, kCamBytes); c.cam = cam; c.main = true; ++n_main;
            g_lastFov = fld<float>(cam, 0x3c4); g_lastAspect = fld<float>(cam, 0x3cc);
            if (!(s_dbg & 16)) drive_centre(cam);
        }
    }
    o_apply(pcam);
}
uint64_t h_store(void* view, void* snap) {
    const uint64_t r = o_store(view, snap); auto& c = g_cur;
    if (view != c.view || !c.main || (s_dbg & 8)) return r;
    void* mgr = at<void*>(gMgr); if (!mgr) return r;
    alignas(16) static uint8_t keepMgr[kMgrBytes], keepCam[kCamBytes];
    memcpy(keepMgr, mgr, kMgrBytes); memcpy(keepCam, &at<uint8_t>(gCamera), kCamBytes); memcpy(c.centre, mgr, sizeof c.centre);
    ++g_nudgeStep; c.only = opt::method.i() > 0 ? int(g_nudgeStep & 1) : -1;       // Stereo Rebuild: the eyes take turns
    for (int e = 0; e < 2; ++e) {
        memcpy(c.eye[e].cam.b, c.cam, kCamBytes); eye_camera(e, c.eye[e].cam.b);
        void* p = c.eye[e].cam.b; o_apply(&p);
        g_nudge = 0; reinterpret_cast<SnapFn>(g_base + kSnap)(mgr, at<void*>(gAlloc)); g_nudge = -1;
        memcpy(c.eye[e].snap, mgr, sizeof c.eye[e].snap);
    }
    memcpy(mgr, keepMgr, kMgrBytes); memcpy(&at<uint8_t>(gCamera), keepCam, kCamBytes);
    c.eyes = true; return r;
}
void transpose(const float* a, float* o) { for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) o[i*4+j] = a[j*4+i]; }
void fill_blob(int e, void* rec, Prev& pv, uint8_t* blob) {
    memcpy(blob, static_cast<uint8_t*>(rec) + kBlobAt, kBlobEnd - kBlobAt);
    auto m = [&](size_t o) { return reinterpret_cast<float*>(blob + o - kBlobAt); };
    const uint8_t* s = static_cast<uint8_t*>(g_cur.eye[e].snap[0]); auto src = [&](size_t o) { return reinterpret_cast<const float*>(s + o); };
    static const uint16_t now[][2] = {{0xd88,0x660},{0xdc8,0x6a0},{0xe08,0x730},{0xe48,0x770},{0xe88,0x7b0},{0xec8,0x7f0},{0xf08,0x830},{0xf48,0x870}};
    for (auto& p : now) memcpy(m(p[0]), src(p[1]), 64);
    memcpy(m(0xf90), src(0x6e0), 16); memcpy(m(0xfc0), src(0x720), 16); memcpy(m(0xfe0), src(0x710), 16);
    Prev cur{}; cur.ok = true;
    memcpy(cur.vp, src(0x770), 64); memcpy(cur.m7b0, src(0x7b0), 64); memcpy(cur.m830, src(0x830), 64); memcpy(cur.m870, src(0x870), 64); memcpy(cur.inv, src(0x6a0), 64); memcpy(cur.m7f0, src(0x7f0), 64); memcpy(cur.pos, src(0x720), 16);
    const Prev& p = pv.ok && s_prev ? pv : cur;
    memcpy(m(0xfd0), p.pos, 16); memcpy(m(0xff0), p.vp, 64); memcpy(m(0x1030), p.m830, 64); memcpy(m(0x1070), p.m7b0, 64); memcpy(m(0x10b0), p.m870, 64);
    alignas(16) float a[16], b[16], t[16]; transpose(p.inv, a); transpose(p.m7f0, b); memcpy(m(0x1100), a, 64);
    memcpy(m(0x1140), reinterpret_cast<MulFn>(g_base + kMul)(a, t, b), 64);
    uint8_t* cam = g_cur.eye[e].cam.b;
    memcpy(m(0x1180), cam + 0x2c0, 64); memcpy(m(0x11c0), cam + 0x300, 64); memcpy(m(0x1200), cam + 0x340, 64); memcpy(m(0x1240), cam + 0x380, 64);
    static const float xy[4][2] = {{0,0},{1,0},{1,1},{0,1}};
    for (int i = 0; i < 4; ++i) {
        float n[4] = {0,0,0,1}, f[4] = {0,0,0,1}; reinterpret_cast<CornerFn>(g_base + kCorner)(cam, xy[i][0], xy[i][1], n, f);
        n[3] = f[3] = 1; memcpy(m(0x1280 + i * 0x20), n, 16); memcpy(m(0x1290 + i * 0x20), f, 16);
    }
    if (g_cur.only < 0 || g_cur.only == e) pv = cur;                       // "last picture" = the last one really drawn for this eye
}
void* h_record(void* view, int a, int b) {
    auto& c = g_cur; static lights::Fix lit; const bool mine = view == c.view && c.eyes;
    if (mine) { void* const s[2] = {c.eye[0].snap[0], c.eye[1].snap[0]}; lights::begin(s); }
    void* rec = o_record(view, a, b); if (mine) lights::end(lit, rec);
    if (!rec || !mine) return rec;
    Hist* h = nullptr; for (auto& x : g_hist) if (x.view == view) h = &x;
    if (!h) { static int next = 0; h = &g_hist[next++ & 7]; *h = Hist{}; h->view = view; }
    const uint32_t s = ++g_serial; Pair& p = g_pairs[s % kPairs]; p.rec.store(nullptr); std::swap(p.lights, lit); p.serial = s; p.gen = c.sp.generation; p.only = c.only;
    memcpy(p.centre, c.centre, sizeof p.centre);
    for (int e = 0; e < 2; ++e) { memcpy(p.snap[e], c.eye[e].snap, sizeof p.snap[e]); fill_blob(e, rec, h->e[e], p.blob[e]);
        const uint8_t *j = static_cast<uint8_t*>(p.snap[e][0]), *u = static_cast<uint8_t*>(p.snap[e][1]); memcpy(p.cam[e].view, j + 0x660, 64); memcpy(p.cam[e].proj, j + 0x730, 64); memcpy(p.cam[e].projPlain, u + 0x730, 64);
        p.cam[e].nearZ = fld<float>(c.eye[e].cam.b, 0x3d8); p.cam[e].farZ = fld<float>(c.eye[e].cam.b, 0x3dc); }
    {   // the HUD card: in the seat's own direction, or in front of the head; on the 3D screen it lies on the screen
        const bool win = vr::window_mode(); const vr::HeadPose &l = c.sp.eyes[0], &q = c.sp.eyes[1]; vr::HeadPose mid = c.sp.head; mid.px = (l.px+q.px)*.5f; mid.py = (l.py+q.py)*.5f; mid.pz = (l.pz+q.pz)*.5f;
        const bool follow = opt::hudFollow.on() && !win; const Rot r = follow ? mul(head_rot(c.sp.head), c.base) : c.base; const V3 o = follow && opt::lean.on() ? c.at + out(c.base, head_pos(mid)) * scale() : c.at;
        const float dist = (win ? opt::screen3dDist.f() : opt::hudDist.f()) * .01f * scale(), wide = (win ? opt::screen3dWidth.f() * .9f : opt::hudWidth.f()) * .005f * scale(), up = win ? 0 : opt::hudUp.f() * .01f * scale();
        const V3 m = o + r.f * dist + r.u * up, R = r.r * wide, U = r.u * (wide * .5625f); p.page = {{m.x, m.y, m.z}, {R.x, R.y, R.z}, {U.x, U.y, U.z}, true};
        markers::take(p.marks, &fld<float>(c.gameCam.b, 0x30), g_lastFov, g_lastAspect); p.aim = p.page; const float k = win ? 1.f : opt::aimDist.f() / opt::hudDist.f();   // the reticle has a distance of its own; seen from the seat it keeps its place and size
        { const float A[3] = {o.x, o.y, o.z}; for (int i = 0; i < 3; ++i) { p.aim.at[i] = A[i] + (p.page.at[i] - A[i]) * k; p.aim.right[i] *= k; p.aim.up[i] *= k; } }
        // the reticle's own card: the same distance and size; while the head aims it stays on the look (upright), moved so that the reticle's point covers what the game aims at
        static ULONGLONG since = 0; const ULONGLONG t = GetTickCount64(); if (!c.aim.on || win) since = t; else {
            Rot a = rot_of(c.aim.view); if (s_aimTrue || c.aim.astray) { const float* g = &fld<float>(c.gameCam.b, 0x30); a = Rot{norm({g[0], g[1], g[2]}), norm({g[4], g[5], g[6]}), norm({g[8], g[9], g[10]})}; }
            float xy[2]{}; if (!reticle::middle(xy)) xy[0] = xy[1] = 0; V3 from = c.at + out(c.base, opt::lean.on() ? head_pos(mid) : V3{}) * scale(); from.y += g_headLift; const float high = wide * .5625f;
            const V3 q2 = from + a.f * dist + a.r * (xy[0] * (p.marks.tanX * dist - wide)) + a.u * (xy[1] * (p.marks.tanY * dist - high)), R2 = a.r * wide, U2 = a.u * high; p.aim = {{q2.x, q2.y, q2.z}, {R2.x, R2.y, R2.z}, {U2.x, U2.y, U2.z}, true};
            if (reticle::lost() && t - since > 400) p.page = p.aim; const float A[3] = {from.x, from.y, from.z}; for (int i = 0; i < 3; ++i) { p.aim.at[i] = A[i] + (p.aim.at[i] - A[i]) * k; p.aim.right[i] *= k; p.aim.up[i] *= k; } }          // its pieces are not known: the whole page goes along
    }
    p.rec.store(rec, std::memory_order_release); ++n_pairs; return rec;
}

// ---- render thread
IDXGISwapChain* g_sc = nullptr; ID3D11Device* g_dev = nullptr; ID3D11DeviceContext* g_ctx = nullptr;
struct Pic { ID3D11Texture2D* t = nullptr; ID3D11RenderTargetView* rtv = nullptr; ID3D11ShaderResourceView* srv = nullptr; D3D11_TEXTURE2D_DESC d{}; };
Pic g_eyePic[2], g_hud, g_ret, g_mrk; bool g_eyeOk[2]{}; bool g_hudOk = false;
bool ensure(Pic& p, D3D11_TEXTURE2D_DESC d, const char* what) {
    if (p.t && p.d.Width == d.Width && p.d.Height == d.Height && p.d.Format == d.Format) return true;
    if (p.rtv) p.rtv->Release(); if (p.srv) p.srv->Release(); if (p.t) p.t->Release(); p = Pic{};
    p.d = d; d.MipLevels = d.ArraySize = 1; d.SampleDesc = {1, 0}; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; d.MiscFlags = 0; d.CPUAccessFlags = 0; d.Usage = D3D11_USAGE_DEFAULT;
    const bool ok = SUCCEEDED(g_dev->CreateTexture2D(&d, nullptr, &p.t)) && SUCCEEDED(g_dev->CreateRenderTargetView(p.t, nullptr, &p.rtv)) && SUCCEEDED(g_dev->CreateShaderResourceView(p.t, nullptr, &p.srv));
    BVR_LOG("[stereo] %s %ux%u format %d%s", what, d.Width, d.Height, int(d.Format), ok ? "" : " FAILED"); return ok;
}
std::atomic<int> g_eyeNow{-1}; std::atomic<bool> s_kept{true}; std::atomic<int> s_mirrorWay{1}, s_noBits{0}; bool g_pairReady = false;
Pair* find(void* rec) { Pair* best = nullptr; for (auto& p : g_pairs) if (p.rec.load(std::memory_order_acquire) == rec && (!best || p.serial > best->serial)) best = &p; return best; }
void put_snapshot(void* dst, const void* src) {
    if (!dst || !src || dst == src) return;
    memcpy(dst, src, kSnapBytes); auto* d = static_cast<uint8_t*>(dst);   // three small tables point into themselves
    fld<void*>(d, 0x18) = d + 0x20; fld<void*>(d, 0x2f8) = d + 0x300; fld<void*>(d, 0x5c8) = d + 0x5d0;
}
void put_eye(Pair& p, void* rec, int e) {
    for (int i = 0; i < 4; ++i) put_snapshot(p.centre[i], p.snap[e][i]);
    auto* r = static_cast<uint8_t*>(rec);
    memcpy(r + kBlobAt, p.blob[e], 0xfa0 - kBlobAt); memcpy(r + 0xfc0, p.blob[e] + (0xfc0 - kBlobAt), kBlobEnd - 0xfc0);
    lights::put(p.lights, e);
}
// While the main view draws, the last full-size colour target it binds is the finished picture; the HUD and menu views draw onto that same target.
int g_pass = -1; bool g_mainDone = false, g_lastPass = false, g_hudPass = false; void* g_inMain = nullptr; bool g_redirect = false; ID3D11Resource* g_final = nullptr; ID3D11Resource* g_lastRt = nullptr; ID3D11Resource* g_lastDs = nullptr;
markers::Set g_marks; EyeCam g_nowCam[2]; markers::Page g_nowPage, g_nowAim; bool g_marksOn = false; uint32_t g_liftNo = 0;
ID3D11ShaderResourceView* g_sharp[2]{}; uint32_t g_drawNo = 0; int g_passes = 0; uint32_t g_outW = 0, g_outH = 0;
std::atomic<uint32_t> n_hudDraws{0}, n_hudViews{0}; uint32_t g_hudSum = 0, g_hudLast = 0;
bool on_setrt(ID3D11DeviceContext*, unsigned n, ID3D11RenderTargetView** rt, ID3D11DepthStencilView** ds) {
    if (g_pass < 0 || !n || !rt || !rt[0]) return false;
    ID3D11Resource* r = nullptr; rt[0]->GetResource(&r); if (!r) return false; r->Release(); history::onMotion = r == static_cast<ID3D11Resource*>(history::motion());   // identity only; the game keeps it alive during the frame
    if (g_inMain) { g_lastRt = r; if (ds && *ds) { ID3D11Resource* z = nullptr; (*ds)->GetResource(&z); if (z) { z->Release(); D3D11_RENDER_TARGET_VIEW_DESC rd; rt[0]->GetDesc(&rd); if (rd.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || !g_lastDs) g_lastDs = z; } } return false; }
    if (g_redirect && r == g_final && g_hud.rtv) { rt[0] = g_hud.rtv; ++n_hudDraws; history::onHud = s_hudAlpha; return true; }
    history::onHud = false; return false;
}
bool dlss_wanted() { return opt::dlssOn.on() && dlss::ready(g_dev); }
void sharpen(int e, Pair& p) {
    g_sharp[e] = nullptr; if (!dlss_wanted()) return; ID3D11Texture2D* depth = nullptr; if (g_lastDs) g_lastDs->QueryInterface(&depth); if (!depth) return;
    const auto& d = g_eyePic[e].d; D3D11_TEXTURE2D_DESC dd; depth->GetDesc(&dd); EyeCam& c = p.cam[e];
    c.jx = (c.proj[8] - c.projPlain[8]) * d.Width * .5f; c.jy = -(c.proj[9] - c.projPlain[9]) * d.Height * .5f;
    if (dd.Width == d.Width && dd.Height == d.Height) { dlss::preset = opt::dlssPreset.i(); dlss::In in{g_eyePic[e].t, depth, history::motion(), c, d.Width, d.Height, g_outW > d.Width ? g_outW : d.Width, g_outH > d.Height ? g_outH : d.Height, g_drawNo, false}; g_sharp[e] = dlss::run(g_ctx, e, in); if (g_sharp[e]) { ID3D11Resource* f = nullptr; g_sharp[e]->GetResource(&f); recorder::take(g_ctx, e, f, depth, history::motion(), p.cam, g_drawNo); f->Release(); } }
    depth->Release();
}
void rebuild_other(int drawn, Pair& p);
void h_view(void* ctx, void* rec) {
    if (g_pass < 0) { o_view(ctx, rec); return; }
    const bool main = !g_mainDone && find(rec);
    if (main) {
        g_inMain = rec; g_lastRt = nullptr; g_lastDs = nullptr; history::begin_pass(g_pass, g_lastPass, g_drawNo, dlss_wanted()); sharptex::begin(); o_view(ctx, rec); sharptex::end(); history::end_pass(); g_inMain = nullptr; g_mainDone = true; g_final = g_lastRt;
        ID3D11Texture2D* t = nullptr;
        if (g_final && g_ctx && SUCCEEDED(g_final->QueryInterface(&t))) {
            D3D11_TEXTURE2D_DESC d{}; t->GetDesc(&d);
            if (ensure(g_eyePic[g_pass], d, g_pass ? "right eye picture" : "left eye picture")) { g_ctx->CopyResource(g_eyePic[g_pass].t, t); g_eyeOk[g_pass] = true; Pair& pr = *find(rec); sharpen(g_pass, pr); if (g_passes == 1 && pr.only == g_pass) rebuild_other(g_pass, pr); }
            if (g_hudPass && ensure(g_hud, d, "HUD layer")) { const float z[4]{}; g_ctx->ClearRenderTargetView(g_hud.rtv, z); float m[32][4]; ensure(g_ret, d, "reticle layer"); ensure(g_mrk, d, "marker layer"); markers::Anchor an[56]; const bool hang = opt::hudMarkers.on(); const int na = hang ? markers::anchors(g_marks, d.Width, d.Height, an, 56) : 0; reticle::begin_frame(m, hang ? markers::cells(g_marks, d.Width, d.Height, m) : 0, d.Width, d.Height, an, na); }
            t->Release();
        }
        return;
    }
    if (!g_mainDone || !s_hudLift) { o_view(ctx, rec); return; }
    if (!g_hudPass) return;                                                // HUD and menus are drawn once, on their own layer (the game empties their lists in its first pass)
    ++n_hudViews; const uint32_t d0 = history::n_draws; g_redirect = true; reticle::begin_view(&fld<float>(rec, 0xe48), s_hudEye && s_hudAlpha ? g_ret.rtv : nullptr, s_hudEye && s_hudAlpha ? g_mrk.rtv : nullptr); o_view(ctx, rec); reticle::end_view(); g_redirect = history::onHud = false; g_hudSum += history::n_draws - d0;
}
// Stereo Rebuild: the eye that was not drawn, from the drawn eye's picture + depth + its own last real picture
std::atomic<uint32_t> n_rebuilt{0};
ID3D11ShaderResourceView* view_of(ID3D11Texture2D* t) {
    static struct { ID3D11Texture2D* t; ID3D11ShaderResourceView* v; } k[4]; static int next = 0; for (auto& x : k) if (x.t == t && x.v) return x.v;
    auto& x = k[next++ & 3]; if (x.v) x.v->Release(); x.t = t; x.v = nullptr; D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); D3D11_SHADER_RESOURCE_VIEW_DESC s{}; s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; s.Texture2D.MipLevels = 1;
    s.Format = d.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ? DXGI_FORMAT_R8G8B8A8_UNORM : d.Format; g_dev->CreateShaderResourceView(t, &s, &x.v); return x.v;
}
void rebuild_other(int drawn, Pair& p) {
    const int o = drawn ^ 1; g_sharp[o] = nullptr; if (!g_lastDs || !g_eyePic[drawn].t) return;
    bvr::gfx::ctxtwin::Straight straight;   // the rebuild works in its own drawing state
    static bool set = false; static int look = 0; if (!set) { set = true; vrc_recon_set(1); } if (look != opt::rebuildLook.i()) { look = opt::rebuildLook.i(); char b[40]; snprintf(b, sizeof b, "recon preset %d", look < 2 ? 2 : look); vrc_recon_cmd(b); vrc_recon_cmd("recon post 1"); }
    ID3D11Texture2D* pic = nullptr; if (g_sharp[drawn]) { ID3D11Resource* r = nullptr; g_sharp[drawn]->GetResource(&r); r->QueryInterface(&pic); r->Release(); } else { pic = g_eyePic[drawn].t; pic->AddRef(); }
    ID3D11RenderTargetView* rt[8]{}; ID3D11DepthStencilView* ds = nullptr; g_ctx->OMGetRenderTargets(8, rt, &ds); g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
    ID3D11Texture2D* out = nullptr; const EyeCam &d = p.cam[drawn], &e = p.cam[o]; static bool wasOsr = false; const bool want = opt::method.i() == 2; if (want != wasOsr) { wasOsr = want; osr::forget(); vrc_recon_forget(); }
    if (want && osr::ready(g_dev)) {
        static LARGE_INTEGER f{}, t0{}; LARGE_INTEGER t; QueryPerformanceCounter(&t); if (!f.QuadPart) QueryPerformanceFrequency(&f); const float ms = t0.QuadPart ? float((t.QuadPart - t0.QuadPart) * 1000. / f.QuadPart) : 11.f; t0 = t;
        ID3D11Texture2D* z = nullptr; g_lastDs->QueryInterface(&z); g_sharp[o] = osr::run(g_ctx, drawn, pic, z, history::motion(), p.cam, ms); if (z) z->Release(); g_eyeOk[o] = g_sharp[o] != nullptr; if (g_eyeOk[o]) ++n_rebuilt;
    }
    { D3D11_TEXTURE2D_DESC z = g_eyePic[drawn].d; vrc_recon_set_render_size(drawn, z.Width, z.Height); }   // the size the game drew at: the rebuild refuses a depth of any other size
    if (!g_eyeOk[o] && vrc_recon_build_post(g_ctx, drawn, pic, g_lastDs, d.view, d.proj, d.projPlain, e.view, e.projPlain, &out) && out) { g_sharp[o] = view_of(out); g_eyeOk[o] = g_sharp[o] != nullptr; if (g_eyeOk[o]) ++n_rebuilt; }
    g_ctx->OMSetRenderTargets(8, rt, ds); for (auto* x : rt) if (x) x->Release(); if (ds) ds->Release(); pic->Release();
}
bool to_headset(ID3D11DeviceContext* ctx, int e, ID3D11Texture2D* dst) {
    if (!g_eyeOk[e & 1]) e ^= 1; Pic& p = g_eyePic[e & 1]; if (!g_eyeOk[e & 1] || !(p.t || g_sharp[e & 1]) || !dst) return false;
    D3D11_TEXTURE2D_DESC d{}; dst->GetDesc(&d);
    // the picture already carries the screen's brightness curve: write it as plain numbers, never through an "sRGB" view (that applies the curve twice)
    auto plain = [](DXGI_FORMAT f) { return f == DXGI_FORMAT_R8G8B8A8_TYPELESS || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? DXGI_FORMAT_R8G8B8A8_UNORM : f == DXGI_FORMAT_B8G8R8A8_TYPELESS || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ? DXGI_FORMAT_B8G8R8A8_UNORM : f; };
    static DXGI_FORMAT told[2]{}; if (told[e & 1] != d.Format) { told[e & 1] = d.Format; BVR_LOG("[stereo] headset image of eye %d: format %d bind %X", e, int(d.Format), d.BindFlags); }
    static Pic step; D3D11_TEXTURE2D_DESC sd = d; sd.Format = plain(d.Format); if (!ensure(step, sd, "hand-over picture")) return false;
    if (!bvr::blit::shift_copy(ctx, step.rtv, d.Width, d.Height, g_sharp[e & 1] ? g_sharp[e & 1] : p.srv, 0)) return false;
    if (g_hudOk && s_hudEye) markers::page(ctx, step.rtv, d.Width, d.Height, g_nowCam[e & 1], g_hud.srv, float(g_hud.d.Width) * .5625f / float(g_hud.d.Height), g_nowPage);
    if (g_hudOk && g_marksOn) markers::draw(ctx, step.rtv, d.Width, d.Height, g_nowCam[e & 1], g_marks, opt::hudWidth.f() / opt::hudDist.f());
    if (g_hudOk && s_hudEye && reticle::used() && g_ret.srv) markers::page(ctx, step.rtv, d.Width, d.Height, g_nowCam[e & 1], g_ret.srv, float(g_ret.d.Width) * .5625f / float(g_ret.d.Height), g_nowAim);
    ctx->CopySubresourceRegion(dst, 0, 0, 0, 0, step.t, 0, nullptr); return true;
}
bool eye_capture(ID3D11DeviceContext* ctx, int eye, ID3D11Texture2D* dst, ID3D11Texture2D*) { return g_pairReady && to_headset(ctx, eye, dst); }
bool other_eye(ID3D11DeviceContext* ctx, int drawn, ID3D11Texture2D*, ID3D11Texture2D* dst) { return g_pairReady && to_headset(ctx, drawn ^ 1, dst); }
// The headset's images are RGBA, the game's screen (and so our HUD layer) is BGRA: a plain copy between the two is silently dropped by the driver, so it is redrawn in RGBA first.
ID3D11Texture2D* hud_texture(ID3D11DeviceContext* ctx) {
    if (!g_hudOk || !g_hud.srv || s_hudEye) return nullptr; static Pic out; D3D11_TEXTURE2D_DESC d = g_hud.d; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    return ensure(out, d, "HUD for the headset") && bvr::blit::shift_copy(ctx, out.rtv, d.Width, d.Height, g_hud.srv, 0) ? out.t : nullptr;
}
std::atomic<bool> g_armed{false}; std::atomic<float> g_rate{0}; std::atomic<uint32_t> n_shown{0};
bool g_holdPresent = false; uint32_t g_genNow = 0;
// the game shows its picture right after the last view drawn to the screen (165840), inside the first pass: held back there, so one shown picture = one finished pair
std::atomic<uint32_t> n_swallowed{0}, n_selfShown{0}; bool g_heldBack = false, g_shownInLast = false; std::atomic<bool> s_filter{true};
void arm() {
    g_pairReady = g_eyeOk[0] || g_eyeOk[1]; g_hudOk = s_hudLift && g_hud.t && g_mainDone;
    if (g_hudOk && g_liftNo != g_drawNo) { g_liftNo = g_drawNo; g_marksOn = opt::hudMarkers.on() && g_marks.ok; if (g_marksOn) reticle::circles(markers::keep), markers::lift(g_dev, g_ctx, g_hud.t, g_hud.rtv, g_marks, reticle::marks_used() ? g_mrk.srv : nullptr, reticle::sorted()); }
    vr::set_camera_mode(true); vr::publish_gameplay_view(true);
    vr::sr_set_present_eye(+1); vr::sr_set_present_afw(true); vr::sr_set_present_gen(g_genNow); if (!g_armed.exchange(true) && g_pairReady) ++n_shown;
}
void h_end(void* ctx) { if (g_passes && !g_holdPresent && !g_shownInLast && !g_heldBack) arm(); o_end(ctx); }
// The one gate every shown picture passes: inside the first eye's pass nothing is shown; inside the last one the pair is complete.
bool on_show(IDXGISwapChain*) {
    if (g_pass < 0 || !g_passes || !s_filter) return false;
    if (g_holdPresent) { ++n_swallowed; g_heldBack = true; return true; }
    g_shownInLast = true;
    if (g_mainDone) arm(); return false;
}
// Before it draws, the game looks up each view's last finished picture (made one frame ago). Our second drawing of the same frame finds none and starts everything again, as after a camera cut.
// It gets the picture the first drawing just finished instead (made "this frame"); history.cpp then hands the smoothing each eye's own.
void h_kept(void* ctx) { const bool second = s_kept && g_pass >= 0 && g_passes == 2 && g_lastPass; if (second) ++at<uint32_t>(gFrameNo); o_kept(ctx); if (second) --at<uint32_t>(gFrameNo); }
// Reflections (settings +0x15a8): from the picture being drawn, the game's own way after a camera cut and in some levels. Its usual way reads the last finished picture, which belongs to the other eye.
// The view's own list of drawing features (first 8 bytes of its settings): bit 17 = the dark oval at the picture's edge, which in a headset looks like a mask before the eyes.
struct ViewWishes {
    struct { uint8_t* set; uint64_t flags; uint8_t way; } keep[64]; int n = 0;
    ViewWishes(void** recs, int count) { for (int i = 0; i < count && n < 64; ++i) if (auto* set = fld<uint8_t*>(recs[i], 0x148)) { bool seen = false; for (int k = 0; k < n; ++k) seen |= keep[k].set == set; if (seen) continue; keep[n++] = {set, fld<uint64_t>(set, 0), set[0x15a8]};
        if (s_mirrorWay == 1) set[0x15a8] = 1; if (!opt::fxDark.on()) fld<uint64_t>(set, 0) &= ~(1ull << 17); if (s_noBits) fld<uint64_t>(set, 0) &= ~(1ull << (s_noBits & 63)); } }
    ~ViewWishes() { for (int i = 0; i < n; ++i) { fld<uint64_t>(keep[i].set, 0) = keep[i].flags; keep[i].set[0x15a8] = keep[i].way; } }
};
void draw_body(int eye) {
    Pair* found[64]; void* recs[64]; int n = 0; uint32_t gen = 0; const int count = at<int>(gCount); void** list = &at<void*>(gViews);
    for (int i = 0; i < count && i < 64; ++i) if (Pair* p = list[i] ? find(list[i]) : nullptr) { found[n] = p; recs[n++] = list[i]; if (!gen) gen = p->gen; }
    if (!opt::stereo.on() || !n || eye != 0) {
        static uint32_t seen = 0; const uint32_t r = n_refused; const bool look = eye == 0 && r != seen && !split_allowed(); seen = r; const uint32_t d = history::n_draws, w = history::n_watched; history::watch = look;
        o_draw(eye); history::watch = false; if (look) judge(history::n_watched != w, history::n_draws - d, false); ++n_drawn1; return;
    }
    const uint32_t smooth0 = history::smoothings();
    if (!g_dev && g_sc) { g_sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_dev)); if (g_dev) { g_dev->GetImmediateContext(&g_ctx); vrc_recon_prepare(g_dev); } }
    g_marks = found[0]->marks; g_nowPage = found[0]->page; g_nowAim = found[0]->aim; g_nowCam[0] = found[0]->cam[0]; g_nowCam[1] = found[0]->cam[1];
    g_hudLast = g_hudSum; g_hudSum = 0; ++g_drawNo; g_sharp[0] = g_sharp[1] = nullptr; g_genNow = gen;
    vr::output_eye_size(&g_outW, &g_outH);                                  // DLSS makes exactly the picture the headset's images hold
    sharptex::scale(dlss_wanted() && g_outW && g_eyePic[1].d.Width ? float(g_eyePic[1].d.Width) / float(g_outW) : 0);
    g_heldBack = g_shownInLast = false; g_eyeOk[0] = g_eyeOk[1] = false; const int only = s_only >= 0 ? s_only.load() : found[0]->only; const bool two = s_twice && only < 0; const int first = two ? 0 : only >= 0 ? only : 1, last = two ? 1 : first;
    ViewWishes wishes(recs, n);
    for (int e = first; e <= last; ++e) {
        for (int i = 0; i < n; ++i) put_eye(*found[i], recs[i], e);
        if (history::probe) for (size_t o : {size_t(0xe48), size_t(0xf08), size_t(0xf48), size_t(0xff0), size_t(0x1030), size_t(0x1070), size_t(0x10b0), size_t(0x1100), size_t(0x1140), size_t(0xfc0), size_t(0xfd0)}) {
            const float* f = reinterpret_cast<const float*>(found[0]->blob[e] + o - kBlobAt); char t[400]; int at = 0; for (int k = 0; k < (o == 0xfc0 || o == 0xfd0 ? 4 : 16); ++k) at += snprintf(t + at, sizeof t - at, "%s%.5g", k % 4 ? " " : " | ", f[k]); BVR_LOG("[probe] ours eye %d +%X:%s", e, unsigned(o), t); }
        history::block = found[0]->blob[e]; g_eyeNow = e; at<uint8_t>(gSecond) = e < last && s_second ? 1 : 0;          // the game's own "another eye follows" mark
        g_mainDone = false; g_lastPass = e == last; g_hudPass = e == first; g_pass = e; g_holdPresent = e < last; g_passes = last - first + 1;
        const uint32_t frame = at<uint32_t>(gFrameNo); const int passNo = at<int>(gPassNo); const uint32_t d0 = history::n_draws;
        if (e == last && two) { if (s_passFrame) at<uint32_t>(gFrameNo) = frame | 0x40000000u; if (s_passNo) at<int>(gPassNo) = 1; }   // data made "for this frame" (camera constants) is made again for this eye
        reticle::begin_pass(); o_draw(0); reticle::end_pass(); at<uint32_t>(gFrameNo) = frame; at<int>(gPassNo) = passNo; g_draws[e] = history::n_draws - d0; g_pass = -1; g_passes = 0; g_holdPresent = false; at<uint8_t>(gSecond) = 0;
    }
    g_eyeNow = -1; for (int i = 0; i < n; ++i) found[i]->rec.store(nullptr);
    if (two) ++n_drawn2; else ++n_drawn1; judge(history::smoothings() != smooth0, g_draws[first], true);
    // the show belongs to the last HUD view, and those are drawn in the first pass only: the show held back there is done here, with the finished pair
    if (g_heldBack && !g_shownInLast && g_sc) { ++n_selfShown; arm(); g_sc->Present(0, 0); }
}
void h_draw(int eye) { draw_body(eye); }

bool same_bytes(uintptr_t rva, const char* hex) {
    const uint8_t* p = g_base + rva; for (; hex[0] && hex[1]; hex += 2, ++p) { char t[3] = {hex[0], hex[1], 0}; if (*p != uint8_t(strtoul(t, nullptr, 16))) return false; } return true;
}
template <class F> bool hook(uintptr_t rva, F mine, F* orig, const char* what) {
    void* t = g_base + rva; const MH_STATUS a = MH_CreateHook(t, reinterpret_cast<void*>(mine), reinterpret_cast<void**>(orig)), b = a == MH_OK ? MH_EnableHook(t) : a;
    if (b != MH_OK) BVR_LOG("[stereo] hook %s FAILED (%s)", what, MH_StatusToString(b)); return b == MH_OK;
}
}  // namespace

bool install() {
    g_base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    // first bytes of every function we call or hook: another game version = no hooks, the flat screen stays
    const struct { uintptr_t rva; const char* hex; } sig[] = {{kDraw, "41574883EC70803D7B83B605"}, {kBuild, "488BC444884018885010555356574154"}, {kApply, "40574881EC80000000488BF9488B09E8"},
        {kEnd, "4883EC2883B98026030000740983B984"}, {kKept, "488BC4555657415441554156"}, {kStore, "488BC4534883EC7080B9802B0000"}, {kSnap, "488BC448894808555356574154"}, {kCorner, "488BC448895808574881ECA0000000"}, {kMul, "488BC44889580848897010574883EC70"}, {0x10def0, "4C8B41184C8BC9488B05"}};
    for (auto& s : sig) if (!same_bytes(s.rva, s.hex)) { BVR_LOG("[stereo] NOT installed: other game version (code at %llX differs)", (unsigned long long)s.rva); return false; }
    MH_Initialize();
    const bool ok = hook<BuildFn>(kBuild, &h_build, &o_build, "build view") & hook<ApplyFn>(kApply, &h_apply, &o_apply, "apply camera") & hook<StoreFn>(kStore, &h_store, &o_store, "store matrices") &
                    hook<RecordFn>(kRecord, &h_record, &o_record, "view record") & hook<ViewFn>(kView, &h_view, &o_view, "draw one view") & hook<RandomFn>(kRandom, &h_random, &o_random, "random number") & hook<DrawFn>(kDraw, &h_draw, &o_draw, "draw views") & hook<EndFn>(kEnd, &h_end, &o_end, "end of a pass") & hook<KeptFn>(kKept, &h_kept, &o_kept, "kept pictures");
    vr::set_render_lead_pct(200);   // the game draws two frames ahead of the show (measured: 22.2 ms at 90 Hz): aim the head pose at the moment the picture is seen
    vr::set_exact_pose_tag(true); vr::set_asym_fov(true); vr::sr_use_render_thread_eyes(true); vr::set_sr_pair_pacing(false); vr::set_pace_sync(false);
    bvr::d3d11_hook::set_present_filter(&on_show); vr::set_eye_synth_hook(&other_eye); vr::set_eye_capture_hook(&eye_capture); vr::set_hud_texture_provider(&hud_texture); bvr::frame_inspector::set_setrt_tap(&on_setrt); bvr::frame_inspector::set_draw_skip(&history::before_draw); bvr::frame_inspector::set_draw_after(&history::after_draw); bvr::frame_inspector::set_draw_indexed_hook(&history::before_indexed); bvr::frame_inspector::set_draw_indexed_after(&history::after_draw); vr::set_camera_mode(false);
    markers::install(g_base); lights::install(g_base); floors::install(g_base); headaim::install(g_base); reticle::install(g_base); sharptex::install(); vr::set_output_percent(opt::outPercent.i());
    BVR_LOG("[stereo] engine hooks %s", ok ? "in" : "INCOMPLETE"); return ok;
}
const Effect kFx[] = {{&opt::fxGlow, 0x475, "Glow", "Light bleeding out of bright things: lightsabers, lamps, the sun."}, {&opt::fxMirror, 0x481, "Floor reflections", "Shiny floors mirror what is on screen. Off is faster."}, {&opt::fxCorner, 0x47f, "Corner shadows", "Soft darkening where things touch. Off is faster."}, {&opt::fxEdge, 0x482, "Shiny brick edges", "Thin highlights along the edges of the bricks."}, {&opt::fxSoft, 0x474, "Soft smoke", "Smoke and dust fade where they touch things instead of cutting hard."}, {&opt::fxWater, 0x47d, "Water and heat ripple", "The picture bends behind water and hot air."}, {&opt::fxSharp, 0x486, "The game's own sharpening", "DLSS already sharpens; try Off when edges glitter."}, {&opt::fxExpo, 0x476, "Auto brightness", "The picture adapts slowly to dark and bright places."}};
constexpr int kFxN = int(sizeof kFx / sizeof *kFx); int g_fxOwn[kFxN]; bool g_fxRead = false;
uint8_t* game_options() { return g_base ? at<uint8_t*>(0x5ad9840) : nullptr; }
void tick_effects() {
    uint8_t* p = game_options(); if (!p) return; bool changed = false; if (!g_fxRead) { g_fxRead = true; for (int i = 0; i < kFxN; ++i) g_fxOwn[i] = p[kFx[i].at]; }
    for (int i = 0; i < kFxN; ++i) { static bool set[kFxN]{}; const int v = kFx[i].o->i(); if (v < 0 && !set[i]) continue; const uint8_t want = uint8_t(v < 0 ? g_fxOwn[i] : v); if (p[kFx[i].at] != want) { p[kFx[i].at] = want; changed = true; } set[i] = v >= 0; }
    for (int off : {0x477, 0x479, 0x47a, 0x483}) if (opt::stereo.on() && p[off]) { p[off] = 0; changed = true; }   // depth of field, speed blur, motion blur, lens dirt: they cut moving figures up in VR
    if (void* flags = changed ? at<void*>(0x5adbce0) : nullptr) reinterpret_cast<void (*)(void*)>(g_base + 0x10def0)(flags);   // the game turns its options into drawing flags once, at the start: do it again
}
const Effect* effects(int* n) { *n = kFxN; return kFx; }
int effect_now(int i) { uint8_t* p = game_options(); return p ? p[kFx[i].at] : 0; }
ULONGLONG g_snapAt = 0;
// 3D on a screen in the room: always, or only while a cutscene runs
void window_tick(bool force = false) {
    const bool want = opt::stereo.on() && (opt::screen3d.on() || (opt::cutScreen.on() && g_bars)); static bool now = false, last = false; static ULONGLONG since = 0; const ULONGLONG t = GetTickCount64();
    if (want != last) { last = want; since = t; } if (!force && (want == now || t - since < 150)) return;
    now = want; vr::set_window_mode(want, opt::screen3dDist.f() * .01f, opt::screen3dWidth.f() * .01f);
}
void snapshot_later() { g_snapAt = GetTickCount64() + 3000; }
void resize_now(int w, int h);
// Rendering resolution, live: 0.8 s after the last choice the game's window takes the new size, the game itself then makes its pictures anew.
ULONGLONG g_sizeAt = 0;
void size_later() { g_sizeAt = GetTickCount64() + 800; }
void want_size(int mode, int* w, int* h) { uint32_t a = 0, b = 0; vr::output_eye_size(&a, &b); *w = int(a * paths::render_share(mode)) & ~7; *h = int(b * paths::render_share(mode)) & ~7; }
void want_size_tick() { if (!g_sizeAt || GetTickCount64() < g_sizeAt) return; g_sizeAt = 0; int w, h; want_size(opt::renderMode.i(), &w, &h); if (w) resize_now(w, h); }
void on_present(IDXGISwapChain* sc) {
    g_sc = sc; settings::tick(); tick_effects();
    if (static bool first = true; first) { first = false; ID3D11Device* d = nullptr; if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&d))) && d) { dlss::ready(d); d->Release(); } }   // before the headset session: nothing waits for a picture yet
    if (static bool lost = false; g_dev && !lost) if (const HRESULT why = g_dev->GetDeviceRemovedReason(); why != S_OK) { lost = true; BVR_LOG("[stereo] GRAPHICS DEVICE LOST: %08X; dlss %s", unsigned(why), dlss::line()); }
    window_tick(); { static int n = 0; if (n < 600 && ++n == 600) settings::window_worked(); }
    { static uint32_t last = 0; static ULONGLONG at = 0; const ULONGLONG t = GetTickCount64(); if (t - at >= 1000) { const uint32_t n = n_shown; if (at) g_rate = (n - last) * 1000.f / float(t - at); last = n; at = t; } }
    { uint32_t w = 0, h = 0; static uint32_t lw = 0, lh = 0; if (vr::recommended_eye_size(&w, &h)) { static uint32_t nw = 0; if (nw != w) { nw = w; settings::note_headset(w, h); } } }
    want_size_tick();
    { static ULONGLONG at2 = 0; static int left = 200; const ULONGLONG t = GetTickCount64(); if (left > 0 && t - at2 > 15000 && opt::stereo.on() && n_pairs) { at2 = t; --left; char z[420]; headaim::line(z, sizeof z); BVR_LOG("[headaim] %s", z); reticle::line(z, sizeof z); BVR_LOG("[reticle] %s", z); floors::line(z, sizeof z); BVR_LOG("[floor] %s; room %.2f, held up %.2f + %.2f", z, g_room, g_seatLift, g_headLift); } }
    if (g_snapAt && GetTickCount64() >= g_snapAt) { g_snapAt = 0; snapshot(); }
    if (s_viewlog > 0) --s_viewlog;
    if (!g_armed.exchange(false)) { g_hudOk = false; g_pairReady = false; vr::sr_set_present_eye(0); vr::sr_set_present_afw(false); vr::set_camera_mode(false); }
}
void recentre() { s_recentre = true; }
void apply_cpu() { s_cpuDirty = 1; }
void apply_all() {
    window_tick(true);
    s_cpuDirty = 1; vr::set_screen_quad(opt::screenDist.f() * .01f, opt::screenWidth.f() * .01f); vr::set_panel_size(opt::panelWidth.f() * .01f, opt::panelDist.f() * .01f);
    vr::set_hud_aspect(16.f / 9.f); vr::set_hud_crop_to_aspect(true); vr::set_hud_quad(opt::hudDist.f() * .01f, opt::hudWidth.f() * .01f, opt::hudUp.f() * .01f); vr::set_hud_head_locked(opt::hudFollow.on());
}
void snapshot() {
    wchar_t d[MAX_PATH]; swprintf_s(d, L"%s\\captures", bvr::log::data_dir()); CreateDirectoryW(d, nullptr); SYSTEMTIME t; GetLocalTime(&t);
    const size_t n = wcslen(d); swprintf_s(d + n, MAX_PATH - n, L"\\%02u%02u%02u_%02u%02u%02u", t.wYear % 100, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond); CreateDirectoryW(d, nullptr); vr::save_eye_pictures(d);
}
float pairs_per_second() { return g_rate; }
void screen_size(uint32_t* w, uint32_t* h) { *w = g_outW; *h = g_outH; }
// test: the game's own way of taking a new window size, while it runs
void resize_now(int w, int h) {
    DXGI_SWAP_CHAIN_DESC d{}; if (!g_sc || FAILED(g_sc->GetDesc(&d)) || w < 640 || h < 480) return; RECT r{0, 0, w, h}; AdjustWindowRect(&r, DWORD(GetWindowLongW(d.OutputWindow, GWL_STYLE)), FALSE);
    BVR_LOG("[stereo] drawing size %d x %d asked for now: %d", w, h, SetWindowPos(d.OutputWindow, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS));
}
void picture_size(uint32_t* w, uint32_t* h) { *w = g_eyePic[1].d.Width; *h = g_eyePic[1].d.Height; }
void draw_tests() {
    auto t = [](const char* id, const char* n, const char* d, std::atomic<bool>& b) { bool v = b; if (theme::toggle_row(id, n, d, &v)) b = v; };
    { bool v = lights::on; if (theme::toggle_row("tl", "Lights worked out for each eye", "Off: both eyes share one answer, as before.", &v)) lights::on = v; }
    { bool v = lights::rects.load() == 1; if (theme::toggle_row("tr", "Light and reflection edges for each eye", "Off: lights and floor reflections are cut off at an upright line, as before.", &v)) lights::rects = v ? 1 : 0; }
    { bool v = reticle::way.load() == 2; if (theme::toggle_row("tq", "Reticle in one piece", "Off: as before, pieces of it can jump to the enemy.", &v)) reticle::way = v ? 2 : 0; } { bool v = reticle::sort; if (theme::toggle_row("to", "HUD pieces stay whole beside a marker", "Off: as before, a marker takes along whatever of the flat HUD lies next to it.", &v)) reticle::sort = v; } t("ta", "Reticle on the game's own aim line", "Only with head aiming. On: shows where the game really aims, a moment late.", s_aimTrue);
    { bool v = markers::bars; if (theme::toggle_row("tb", "Health bars at the enemy", "Off: as before, on the flat HUD unless an icon is near.", &v)) markers::bars = v; bool f = markers::show != 0; if (theme::toggle_row("tf", "Yellow frames round lifted markers", "Shows what is cut out of the HUD and hung in the world.", &f)) markers::show = f; }
    t("ts", "Same picture in both eyes", "Any difference that remains is a fault.", s_same); t("tw", "Draw both eyes", "Off: one eye, shown to both.", s_twice); t("tp", "Each eye remembers its own last camera", "Off: for comparing.", s_prev);
}
const char* status() {
    static char b[500]; uint32_t w = 0, f = 0, hit = 0, mis = 0; vr::afw_counts(&w, &f); vr::exact_pose_tag_stats(&hit, &mis);
    snprintf(b, sizeof b, "views built %u, main %u, pairs %u; drawn twice %u once %u; submitted both %u flat %u; HUD views %u targets %u; pose tags %u hit %u miss; game lens %.1f deg, shape %.3f; scale %.2f",
             n_builds.load(), n_main.load(), n_pairs.load(), n_drawn2.load(), n_drawn1.load(), w, f, n_hudViews.load(), n_hudDraws.load(), hit, mis, g_lastFov * 57.2958f, g_lastAspect, scale());
    return b;
}
bool command(const char* cmd, const char* a) {
    const float v = a && *a ? float(atof(a)) : 1.f; const bool on = v != 0;
    struct { const char* n; std::atomic<bool>* p; } sw[] = {{"eyesame", &s_same}, {"twice", &s_twice}, {"eyeprev", &s_prev}, {"hudlift", &s_hudLift}, {"hudineye", &s_hudEye}, {"hudalpha", &s_hudAlpha}, {"secondmark", &s_second}, {"showfilter", &s_filter}, {"secondkept", &s_kept}, {"aimtrue", &s_aimTrue}}; if (reticle::command(cmd, a) || headaim::command(cmd, a)) return true; if (!strcmp(cmd, "twins")) { history::twins = on; return true; } if (!strcmp(cmd, "sameexposure")) { history::sharedExposure = on; return true; }
    if (!strcmp(cmd, "objprev")) { const long o = strtol(a ? a : "0", nullptr, 16); const long k = o < 0 ? -o : o; if (!k || (k >= 0xd88 && k <= 0x1300 - 64)) history::objPrev = int(o); BVR_LOG("[history] objprev %d", history::objPrev); return true; }
    if (!strcmp(cmd, "hudprobe")) { history::hudProbe = int(v); return true; }
   
    if (!strcmp(cmd, "mvprobe")) { history::probe = int(v); return true; }
    if (!strcmp(cmd, "dlsstest")) { dlss::test = int(v); dlss::forget_safe(); return true; } if (!strcmp(cmd, "dlssblank")) { dlss::blank = int(v); return true; } if (!strcmp(cmd, "dlsscb")) { dlss::keepCb = on; return true; } if (!strcmp(cmd, "dlssnet")) { dlss::net = on; dlss::forget_safe(); return true; } if (!strcmp(cmd, "dlssswap")) { dlss::swapState = on; dlss::forget_safe(); return true; }
    if (!strcmp(cmd, "record")) { recorder::want = int(v); return true; } if (!strcmp(cmd, "mvsave")) { dlss::save = osr::saveCams = 2; return true; } if (!strcmp(cmd, "mvnudge")) { dlss::plain = on; return true; }
    if (!strcmp(cmd, "mvstat")) { dlss::stat = int(v); return true; }
    if (!strcmp(cmd, "mvsign")) { dlss::mvSign = v; return true; };
    for (auto& s : sw) if (!strcmp(cmd, s.n)) { *s.p = on; BVR_LOG("[stereo] %s %s", cmd, on ? "on" : "off"); return true; }
    if (!strcmp(cmd, "flatcards")) { s_cards = int(v); if (s_cards == 2) g_world = false; BVR_LOG("[stereo] flatcards %d", s_cards.load()); return true; }
    if (!strcmp(cmd, "passframe")) { s_passFrame = int(v); return true; } if (!strcmp(cmd, "passno")) { s_passNo = int(v); return true; }
    if (!strcmp(cmd, "markmode")) { markers::mode = int(v); return true; } if (!strcmp(cmd, "markdump")) { markers::dump(); BVR_LOG("[markers] game camera lens %.4f shape %.4f", g_lastFov, g_lastAspect); return true; }
    if (!strcmp(cmd, "bars")) { markers::bars = on; return true; } if (!strcmp(cmd, "markedges")) { markers::edges = on; return true; } if (!strcmp(cmd, "barcell")) { if (a) sscanf_s(a, "%f %f", &markers::barW, &markers::barH); return true; }
    if (!strcmp(cmd, "headaim")) { opt::headAim.set(v); return true; }
    if (!strcmp(cmd, "markshow")) { markers::show = int(v); return true; } if (!strcmp(cmd, "markcell")) { markers::cellSize = v; return true; }
    if (!strcmp(cmd, "savehud")) {                                         // the HUD layer and the panel as they are handed to the headset
        wchar_t f[MAX_PATH]; const wchar_t* dir = bvr::log::data_dir();
        swprintf_s(f, L"%s\\hud.bmp", dir); const bool h = g_hud.t && bvr::gfx_hud::save_texture_bmp(g_ctx, g_hud.t, f);
        swprintf_s(f, L"%s\\hud_markers.bmp", dir); if (g_mrk.t && reticle::marks_used()) bvr::gfx_hud::save_texture_bmp(g_ctx, g_mrk.t, f);
        swprintf_s(f, L"%s\\panel.bmp", dir); ID3D11Texture2D* p = vr::panel_texture(); const bool q = p && bvr::gfx_hud::save_texture_bmp(g_ctx, p, f);
        ID3D11Predicate* pr = nullptr; BOOL pv = 0; g_ctx->GetPredication(&pr, &pv); BVR_LOG("[stereo] saved: HUD %s, panel %s, conditional drawing %s", h ? "yes" : "no", q ? "yes" : "no", pr ? "ON" : "off"); if (pr) pr->Release(); char f2[400]; panel::draw_facts(f2, sizeof f2); BVR_LOG("[panel] %s", f2); return true;
    }
    if (!strcmp(cmd, "builddbg")) { s_dbg = int(v); return true; }
    if (!strcmp(cmd, "onlyeye")) { s_only = int(v); return true; }
    if (!strcmp(cmd, "recentre")) { s_recentre = true; return true; }
    if (!strcmp(cmd, "viewlog")) { s_viewlog = int(v); return true; }
    if (!strcmp(cmd, "recon")) { char l[80]; snprintf(l, sizeof l, "recon %s", a ? a : ""); if (a && *a) vrc_recon_cmd(l); BVR_LOG("[recon] %s", vrc_recon_diag()); return true; }
    if (!strcmp(cmd, "nofeature")) { s_noBits = int(v); return true; } if (!strcmp(cmd, "mirrorway")) { s_mirrorWay = int(v); return true; } if (!strcmp(cmd, "osrsign")) { osr::motionSign = v; return true; } if (!strcmp(cmd, "osrobj")) { osr::objectMotion = int(v); return true; }
    if (!strcmp(cmd, "remake")) { vr::set_output_percent(opt::outPercent.i()); vr::remake_eye_images(); return true; }
    if (!strcmp(cmd, "rendermode")) { opt::renderMode.set(v); size_later(); return true; }
    if (!strcmp(cmd, "drawnow")) { int w = 0, h = 0; if (a && sscanf_s(a, "%d %d", &w, &h) == 2) resize_now(w & ~7, h & ~7); return true; }
    if (!strcmp(cmd, "applyall")) { apply_all(); return true; }
    if (!strcmp(cmd, "ownpics")) { s_ownPics = atoi(a) != 0; BVR_LOG("[stereo] views with their own picture: %s", s_ownPics ? "left alone" : "as before"); return true; }
    if (!strcmp(cmd, "floormask")) { floors::mask = atoi(a) & 255; BVR_LOG("[floor] looks for kind %d", floors::mask.load()); return true; }
    if (!strcmp(cmd, "lightrect")) { const int v = atoi(a); lights::rects = v < 0 ? 0 : v > 2 ? 2 : v; BVR_LOG("[lights] rectangles: %s", v <= 0 ? "shared" : v == 1 ? "per eye" : "whole picture"); return true; }
    if (!strcmp(cmd, "eyelights")) { lights::on = on; BVR_LOG("[lights] per eye %s", on ? "on" : "off"); return true; }
    if (!strcmp(cmd, "st")) { char q[260]; floors::line(q, sizeof q); BVR_LOG("[floor] %s; lowest eye height %.2f (%s), seat held up %.2f, head %.2f; views with their own picture %u", q, g_floor.y, g_floor.have ? "on" : "off", g_seatLift, g_headLift, n_ownPic.load()); lights::line(q, sizeof q); BVR_LOG("[lights] %s", q); { char z[320]; lights::rect_line(z, sizeof z); BVR_LOG("[lights] %s", z); } sharptex::line(q, sizeof q); BVR_LOG("[textures] %s", q); char h[200]; history::line(h, sizeof h); BVR_LOG("[stereo] %s; draws left %u right %u hud %u; early shows held back %u, shown by us %u", status(), g_draws[0], g_draws[1], g_hudLast, n_swallowed.load(), n_selfShown.load()); { char z[420]; reticle::line(z, sizeof z); BVR_LOG("[reticle] %s", z); headaim::line(z, sizeof z); BVR_LOG("[headaim] %s", z); } BVR_LOG("[markers] %s", markers::line()); BVR_LOG("[stereo] %s; dlss %s; rebuilt %u; osr %s; %.1f pictures/s; cpu %s", h, dlss::line(), n_rebuilt.load(), osr::line(), g_rate.load(), g_cpuLine); return true; }
    return false;
}
}  // namespace mod::stereo
