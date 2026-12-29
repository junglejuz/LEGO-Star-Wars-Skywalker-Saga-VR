#include "reticle.hpp"
#include "core/util/log.h"
#include <windows.h>
#include <d3d11_1.h>
#include <MinHook.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
namespace mod::reticle {
std::atomic<int> way{2}; std::atomic<bool> sort{true};
namespace {
// TargetingReticule2DProcessor / 3DProcessor, their steps: +30 far, +38 near, +40 lock = weak pointers to page places (object - 40, vector at +130); kSize gives the page's size (counted from the lower left, like the markers).
constexpr uintptr_t k2D = 0xcc1a70, k3D = 0xcc1d10, kSize = 0xcbdd00, kMap = 0x171d90, kDone = 0x174090;
using StepFn = void (*)(uint8_t*); using SizeFn = float* (*)(uint8_t*, float*); using MapFn = void* (*)(void*, uint8_t*); using DoneFn = void (*)(void*, uint8_t*);
StepFn o_2d, o_3d; SizeFn f_size; MapFn o_map; DoneFn o_done; std::mutex g_m;
struct Seen { void* id; float at[3][2]; bool ok[3]; ULONGLONG when; int kind, player, hidden; } g_seen[4]{}; std::atomic<ULONGLONG> g_shown{0};
std::atomic<uint32_t> n_steps{0}, n_pieces{0}, n_ret{0}, n_unknown{0}, n_both{0}; std::atomic<int> s_near{0}; float s_radius = .05f;
bool read(uint8_t* p, Seen& s, const float* size) {                        // our own reads only
    __try { for (int i = 0; i < 3; ++i) { s.ok[i] = false; void** w = *reinterpret_cast<void***>(p + 0x30 + i * 8); uint8_t* v = w ? static_cast<uint8_t*>(*w) : nullptr; if (!v) continue; const float* f = reinterpret_cast<float*>(v - 0x40 + 0x130);
              const float x = f[0] / size[0], y = f[1] / size[1]; if (!(x > -.2f && x < 1.2f && y > -.2f && y < 1.2f)) continue; s.at[i][0] = x; s.at[i][1] = y; s.ok[i] = true; }
          s.player = *reinterpret_cast<int*>(p + 0xe8); s.hidden = p[0xec]; return s.ok[0] || s.ok[1] || s.ok[2]; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void took(uint8_t* p, int kind) {
    ++n_steps; alignas(16) float size[4]{}; f_size(p, size); if (!(size[0] > 100 && size[1] > 100)) { size[0] = 1920; size[1] = 1080; } Seen s{}; s.id = p; s.kind = kind; s.when = GetTickCount64(); if (!read(p, s, size)) return;
    std::lock_guard<std::mutex> l(g_m); Seen* to = nullptr; for (auto& x : g_seen) if (x.id == p) to = &x; if (!to) for (auto& x : g_seen) if (!to || x.when < to->when) to = &x; *to = s; g_shown = s.when;
}
void h_2d(uint8_t* p) { o_2d(p); took(p, 2); }
void h_3d(uint8_t* p) { o_3d(p); took(p, 3); }

// ---- drawing thread: what the game wrote into the HUD shaders' constants, kept from its own "map" and "done"
constexpr unsigned kKeep = 4096; struct Kept { ID3D11Buffer* b; unsigned bytes; uint8_t is[kKeep]; }; Kept g_kept[128]; int g_next = 0; std::atomic<int> s_wide{-1}; std::atomic<uint32_t> n_known{0}, n_fills{0}; int g_autoNear = 60, g_autoUnknown = 16; bool wide() { return s_wide > 0 || (s_wide < 0 && !n_known && n_unknown > 300); } struct Open { uint8_t* obj; void* p; } g_open[16]{}; thread_local bool t_view = false, t_pass = false;
void* h_map(void* a, uint8_t* o) { void* p = o_map(a, o); if ((t_view || t_pass) && p && o) { Open* e = nullptr; for (auto& x : g_open) if (x.obj == o) e = &x; if (!e) for (auto& x : g_open) if (!x.obj) { e = &x; break; } if (e) *e = {o, p}; } return p; }
void h_done(void* a, uint8_t* o) {
    if ((t_view || t_pass) && o) for (auto& x : g_open) if (x.obj == o) {
        ID3D11Buffer* b = *reinterpret_cast<ID3D11Buffer**>(o + 0x18); x.obj = nullptr; if (!b) break; D3D11_BUFFER_DESC d; b->GetDesc(&d); if (!(d.BindFlags & D3D11_BIND_CONSTANT_BUFFER) || d.ByteWidth < 64) break;
        note_constants(b, x.p, d.ByteWidth); break; }
    o_done(a, o);
}
// the first place matrix in the constants the drawing uses: b2 or b3, whichever holds one (32 places of 64 bytes)
bool place(ID3D11DeviceContext* c, float at[3], int& slot) {
    ID3D11Buffer* b[4]{}; UINT first[4]{}, num[4]{}; ID3D11DeviceContext1* c1 = nullptr; c->QueryInterface(&c1); if (c1) { c1->VSGetConstantBuffers1(0, 4, b, first, num); c1->Release(); } else c->VSGetConstantBuffers(0, 4, b);
    bool got = false; for (const int large : {1, 0}) for (int i = 3; i >= 1 && !got; --i) if (b[i]) for (auto& k : g_kept) if (k.b == b[i]) {
        const size_t from = size_t(first[i]) * 16; if (from + 64 > k.bytes || (k.bytes >= 2048) != (large != 0)) break; float m[16]; memcpy(m, k.is + from, 64); auto z = [](float x) { return fabsf(x) < 1e-5f; }; if (!z(m[15] - 1)) break;
        if (z(m[3]) && z(m[7]) && z(m[11])) { at[0] = m[12]; at[1] = m[13]; at[2] = m[14]; got = true; } else if (z(m[12]) && z(m[13]) && z(m[14])) { at[0] = m[3]; at[1] = m[7]; at[2] = m[11]; got = true; } slot = i; break; }
    for (auto* x : b) if (x) x->Release(); return got;
}
struct Vote { uint64_t key; int v; } g_votes[256]{};
uint64_t material(ID3D11DeviceContext* c) {
    ID3D11PixelShader* p = nullptr; ID3D11ShaderResourceView* s[4]{}; c->PSGetShader(&p, nullptr, nullptr); c->PSGetShaderResources(0, 4, s); uint64_t h = 1469598103934665603ull; auto mix = [&](void* x) { h = (h ^ (reinterpret_cast<uint64_t>(x) >> 4)) * 1099511628211ull; }; mix(p); for (auto* x : s) mix(x);
    if (p) p->Release(); for (auto* x : s) if (x) x->Release(); return h ? h : 1;
}
float g_mark[32][4]; int g_marks = 0; uint32_t g_w = 1, g_h = 1; float g_vp[16]; ID3D11RenderTargetView *g_own = nullptr, *g_was = nullptr; bool g_used = false, g_active = false; float g_place[12][2]; int g_places = 0;
// ---- marker pieces. A marker's pieces are drawn round the point it hangs at (LIVE 2026-12-28: icons within .001, a bar's within .05) and move with it; a piece of the page keeps its place. So: near a marker = the marker's,
// unless it has lain at that very place before the marker came, or stays there while the marker moves on.
struct Spot { uint64_t key, other; float u, v, mu, mv, lu, lv; int age; bool lifted, sheet; }; Spot g_spots[2][512]; int g_nSpot[2]{}, g_now = 0, g_step = 1, g_skip = 0; markers::Anchor g_anch[56]; int g_nAnch = 0; bool g_anyOn = false, g_track = false, g_marksUsed = false;
ID3D11RenderTargetView* g_ownMarks = nullptr; uint32_t g_readNow = 0, g_blindNow = 0; bool g_sortedNow = false; std::atomic<uint32_t> n_lifted{0}, n_held{0}; int g_logLift = 40, g_logHeld = 40, g_logView = 3; double g_ms = 0; uint32_t g_msN = 0; constexpr float kSame = .0012f; constexpr int kOld = 45;
bool marker_piece(float u, float v, uint64_t key) {
    const markers::Anchor* m = nullptr; bool edge = false; float best = 1; for (int i = 0; i < g_nAnch; ++i) { const auto& a = g_anch[i]; const float x = fabsf(u - a.u) / a.du, y = fabsf(v - a.v) / a.dv, d = x > y ? x : y; if (a.off) edge |= d < 1; else if (d < best) { best = d; m = &a; } }
    const Spot* was = nullptr; bool same = false; best = 2; for (int i = 0; i < g_nSpot[g_now ^ 1]; ++i) { const Spot& s = g_spots[g_now ^ 1][i]; const float a = fabsf(s.u - u), b = fabsf(s.v - v), d = (a > b ? a : b) / kSame; const bool k = s.key == key || s.other == key;
        if (d < 1 && (k || (!m && d < .15f)) && d + (k ? 0 : 1) < best) { best = d + (k ? 0 : 1); was = &s; same = k; } }      // some pieces change between two materials: both are remembered while no marker is near. Another piece that only passes over this place is not the one that lies here
    Spot n{}; if (was) { n = *was; n.age = n.age < 9999 ? n.age + g_step : n.age; } else { n.u = u; n.v = v; } if (!was) n.key = key; else if (!same) { n.other = n.key; n.key = key; } n.lifted = false;
    if (edge) n.age = 0; else if (m && !n.sheet) {
        if (was && !was->lifted && was->age >= kOld) n.sheet = true;       // lay there long before
        else { const bool first = !was || !was->lifted || fabsf(m->u - n.lu) > .02f || fabsf(m->v - n.lv) > .02f; if (first) { n.mu = m->u; n.mv = m->v; } n.lu = m->u; n.lv = m->v;
            n.sheet = fabsf(m->u - n.mu) > .006f || (!m->bar && fabsf(m->v - n.mv) > .006f); n.lifted = !n.sheet; }     // the marker went on without it (the game itself holds a bar's height still for a while: only sideways counts there)
    }
    if (m && !edge) { if (!n.lifted) ++n_held; int& left = n.lifted ? g_logLift : g_logHeld; if (left > 0 && (!was || was->lifted != n.lifted)) { --left; BVR_LOG("[hud] piece at %.4f %.4f, %+.4f %+.4f from a%s: %s (known here for %d frames)", u, v, u - m->u, v - m->v, m->bar ? " health bar" : "n icon", n.lifted ? "goes with it" : "stays on the page", n.age); } }
    if (!m) n.sheet = false; if (g_nSpot[g_now] < 512) g_spots[g_now][g_nSpot[g_now]++] = n; return n.lifted;
}
}  // namespace
bool belongs(float away, float inMark, int& votes) {
    const bool ret = away < 1, mark = inMark < 1; if (!ret) { if (mark && votes > -60) --votes; return false; } if (!mark) { if (votes < 60) ++votes; return true; }
    if (votes > 5) return true; if (votes < -5) return false; return away < .12f || inMark > .35f;   // both at once and never seen apart: dead centre, or far from the marker's middle
}
void note_constants(ID3D11Buffer* b, const void* p, unsigned bytes) { Kept* k = nullptr; for (auto& y : g_kept) if (y.b == b) k = &y; if (!k) k = &g_kept[g_next++ & 127]; ++n_fills; k->b = b; k->bytes = bytes < kKeep ? bytes : kKeep; memcpy(k->is, p, k->bytes); }
void note_place(float x, float y) { Seen s{}; s.id = &g_seen[0]; s.when = GetTickCount64(); s.at[0][0] = x; s.at[0][1] = y; s.ok[0] = true; std::lock_guard<std::mutex> l(g_m); g_seen[0] = s; g_shown = s.when; }
bool install(uint8_t* b) {
    static const struct { uintptr_t at; uint8_t is[8]; } sig[] = {{k2D, {0x40,0x53,0x48,0x83,0xEC,0x40,0x48,0xC7}}, {k3D, {0x48,0x8B,0xC4,0x55,0x57,0x41,0x56,0x48}}, {kSize, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C}}, {kMap, {0x48,0x83,0xEC,0x48,0x48,0x8B,0x0D,0x25}}, {kDone, {0x48,0x8B,0x0D,0x29,0x7B,0x96,0x05,0x45}}};
    for (auto& s : sig) if (memcmp(b + s.at, s.is, 8)) { BVR_LOG("[reticle] NOT installed: other game version (%llX)", (unsigned long long)s.at); return false; }
    f_size = reinterpret_cast<SizeFn>(b + kSize); auto put = [&](uintptr_t at, void* mine, void** orig) { return MH_CreateHook(b + at, mine, orig) == MH_OK && MH_EnableHook(b + at) == MH_OK; };
    const bool ok = put(k2D, reinterpret_cast<void*>(&h_2d), reinterpret_cast<void**>(&o_2d)) & put(k3D, reinterpret_cast<void*>(&h_3d), reinterpret_cast<void**>(&o_3d)) & put(kMap, reinterpret_cast<void*>(&h_map), reinterpret_cast<void**>(&o_map)) & put(kDone, reinterpret_cast<void*>(&h_done), reinterpret_cast<void**>(&o_done));
    BVR_LOG("[reticle] hooks %s", ok ? "in" : "INCOMPLETE"); return ok;
}
bool shown() { const ULONGLONG t = g_shown; return t && GetTickCount64() - t < 250; }
// The steps may run while no reticle is drawn: "no piece now" proves nothing, "never a piece" does.
bool lost() { return way == 1 || (way == 2 && shown() && !n_ret); }
bool middle(float xy[2]) { if (!shown()) return false; std::lock_guard<std::mutex> l(g_m); const Seen* s = nullptr; for (auto& x : g_seen) if (x.id && x.when && (!s || x.when > s->when)) s = &x; if (!s) return false; const int i = s->ok[0] ? 0 : s->ok[1] ? 1 : 2; if (!s->ok[i]) return false; xy[0] = s->at[i][0] * 2 - 1; xy[1] = s->at[i][1] * 2 - 1; return fabsf(xy[0]) < .9f && fabsf(xy[1]) < .9f; }
void begin_frame(const float (*marks)[4], int n, uint32_t w, uint32_t h, const markers::Anchor* an, int nAn) {
    g_sortedNow = false; g_marksUsed = false; g_readNow = g_blindNow = 0; g_nAnch = an ? (nAn > 56 ? 56 : nAn) : 0; g_anyOn = false; for (int i = 0; i < g_nAnch; ++i) { g_anch[i] = an[i]; g_anyOn |= !an[i].off; }
    g_track = sort && (g_anyOn || ++g_skip >= 9); g_step = g_anyOn && !g_skip ? 1 : g_skip ? g_skip : 1; if (g_track) { g_skip = 0; g_now ^= 1; g_nSpot[g_now] = 0; }   // no marker about: a look at every ninth frame (odd: both of two changing materials get seen) is enough to know what lies on the page
    g_used = false; g_w = w ? w : 1; g_h = h ? h : 1; g_marks = n > 32 ? 32 : n; if (g_marks) memcpy(g_mark, marks, sizeof(float) * 4 * g_marks); g_places = 0; const float band = float(g_w) * .5625f / float(g_h); const ULONGLONG t = GetTickCount64();
    if (way > 0 && shown()) { std::lock_guard<std::mutex> l(g_m); for (auto& s : g_seen) if (s.id && t - s.when < 250) for (int i = 0; i < 3; ++i) if (s.ok[i] && g_places < 12) { g_place[g_places][0] = s.at[i][0]; g_place[g_places++][1] = .5f - band * (s.at[i][1] - .5f); } }
}
void begin_view(const float* vp, ID3D11RenderTargetView* own, ID3D11RenderTargetView* ownMarks) { memcpy(g_vp, vp, 64); g_own = own; g_ownMarks = ownMarks; g_active = way == 2 && g_places && own; g_track = g_track && ownMarks; t_view = g_active || g_track || s_near > 0; }
void end_view() { t_view = g_active = false; g_sortedNow = g_track && g_anyOn && g_readNow > g_blindNow * 4; }
bool sorted() { return g_sortedNow; }
bool marks_used() { return g_marksUsed; }
void begin_pass() { t_pass = (way == 2 || sort) && wide(); for (auto& x : g_open) x.obj = nullptr; static bool told = false; if (t_pass && !told) { told = true; BVR_LOG("[reticle] no HUD place could be read in %u pieces: now noted during the whole drawing", n_unknown.load()); } }
void end_pass() { t_pass = false; for (auto& x : g_open) x.obj = nullptr; }
bool used() { return g_used; }
void circles(float out[4][4]) { memset(out, 0, 64); if (!lost() || g_used) return; for (int i = 0; i < 4 && i < g_places; ++i) { out[i][0] = g_place[i][0]; out[i][1] = g_place[i][1]; out[i][2] = s_radius; out[i][3] = s_radius * float(g_w) / float(g_h); } }
void before(ID3D11DeviceContext* c, unsigned corners) {
    if (!t_view) return; struct Clock { LARGE_INTEGER a; Clock() { QueryPerformanceCounter(&a); } ~Clock() { LARGE_INTEGER b, f; QueryPerformanceCounter(&b); QueryPerformanceFrequency(&f); g_ms += double(b.QuadPart - a.QuadPart) * 1000. / double(f.QuadPart); ++g_msN; } } clock; ++n_pieces; float at[3]; int slot = -1; const bool got = place(c, at, slot); float u = -9, v = -9;
    if (got) { const float *M = g_vp, x = at[0]*M[0] + at[1]*M[4] + at[2]*M[8] + M[12], y = at[0]*M[1] + at[1]*M[5] + at[2]*M[9] + M[13], w = at[0]*M[3] + at[1]*M[7] + at[2]*M[11] + M[15]; if (w > 1e-4f) { u = .5f + .5f * x / w; v = .5f - .5f * y / w;
            D3D11_VIEWPORT q[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]; UINT nq = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE; c->RSGetViewports(&nq, q); if (nq && q[0].Width > 1) { u = (q[0].TopLeftX + u * q[0].Width) / float(g_w); v = (q[0].TopLeftY + v * q[0].Height) / float(g_h); if (g_logView > 0) { --g_logView; BVR_LOG("[hud] drawn into %.0f %.0f, %.0f x %.0f of the layer %u x %u", q[0].TopLeftX, q[0].TopLeftY, q[0].Width, q[0].Height, g_w, g_h); } } }   // the page is a band in the middle of the layer
        ++n_known; ++g_readNow; } else { ++n_unknown; ++g_blindNow; }
    float away = 99, in = 99; const float tall = float(g_h) / float(g_w); for (int i = 0; i < g_places; ++i) { const float a = u - g_place[i][0], b = (v - g_place[i][1]) * tall, d = sqrtf(a*a + b*b) / s_radius; if (d < away) away = d; }
    for (int i = 0; i < g_marks; ++i) { const float a = fabsf(u - g_mark[i][0]) / g_mark[i][2], b = fabsf(v - g_mark[i][1]) / g_mark[i][3], d = a > b ? a : b; if (d < in) in = d; }
    const uint64_t key = material(c); Vote* w = nullptr; for (int i = 0; i < 8 && !w; ++i) { Vote& e = g_votes[(key + i) & 255]; if (e.key == key || !e.key) w = &e; } if (!w) { w = &g_votes[key & 255]; *w = {}; } w->key = key; const int had = w->v;
    const bool mine = got && belongs(away, in, w->v); if (away < 1 && in < 1) ++n_both;
    const bool near1 = got && away < 1 && g_autoNear > 0, blind = !got && g_autoUnknown > 0; if (near1) --g_autoNear; if (blind) --g_autoUnknown;
    if (!got && (blind || s_near > 0)) { ID3D11Buffer* b[6]{}; c->VSGetConstantBuffers(0, 6, b); char t[300]; int n = 0; t[0] = 0; for (int i = 0; i < 6; ++i) if (b[i]) { D3D11_BUFFER_DESC d; b[i]->GetDesc(&d); bool k = false; for (auto& y : g_kept) k |= y.b == b[i]; n += snprintf(t + n, sizeof t - n, " b%d %u bytes use %d%s", i, d.ByteWidth, int(d.Usage), k ? " noted" : ""); b[i]->Release(); } BVR_LOG("[reticle] a piece without a readable place, %u corners:%s", corners, t); }
    if (s_near > 0 || near1) { if (s_near > 0) --s_near; BVR_LOG("[reticle] piece, %u corners, material %016llX votes %d: place %s b%d %.3f %.3f %.3f -> page %.4f %.4f; from the reticle %.2f, marker %.2f -> %s", corners, (unsigned long long)key, had, got ? "read" : "UNKNOWN", slot, got ? at[0] : 0, got ? at[1] : 0, got ? at[2] : 0, u, v, away, in, mine ? "RETICLE" : "page"); }
    if (!(mine && g_active) && g_track && got && marker_piece(u, v, key)) {
        ID3D11DepthStencilView* z = nullptr; c->OMGetRenderTargets(1, &g_was, &z); if (!g_marksUsed) { const float none[4]{}; c->ClearRenderTargetView(g_ownMarks, none); g_marksUsed = true; } c->OMSetRenderTargets(1, &g_ownMarks, z); if (z) z->Release(); ++n_lifted; return;
    }
    if (!mine || !g_active) return; ID3D11DepthStencilView* z = nullptr; c->OMGetRenderTargets(1, &g_was, &z); if (!g_used) { const float none[4]{}; c->ClearRenderTargetView(g_own, none); g_used = true; }
    c->OMSetRenderTargets(1, &g_own, z); if (z) z->Release(); ++n_ret;
}
void after(ID3D11DeviceContext* c) { if (!g_was) return; ID3D11RenderTargetView* r = nullptr; ID3D11DepthStencilView* z = nullptr; c->OMGetRenderTargets(1, &r, &z); c->OMSetRenderTargets(1, &g_was, z); if (r) r->Release(); if (z) z->Release(); g_was->Release(); g_was = nullptr; }
void line(char* b, size_t n) {
    std::lock_guard<std::mutex> l(g_m); const Seen* s = &g_seen[0]; for (auto& x : g_seen) if (x.when > s->when) s = &x; auto X = [&](int i, int j) { return s->ok[i] ? s->at[i][j] : -1.f; };
    snprintf(b, n, "reticle way %d, %s%s, kind %dD player %d hidden %d; far %.3f %.3f near %.3f %.3f lock %.3f %.3f; steps %u, HUD pieces looked at %u, reticle's %u, unreadable %u, readable %u, fills %u%s, close to a marker too %u; hung in the world %u, near a marker but left on the page %u, %.4f ms a piece", way.load(), shown() ? "shown" : "not shown", lost() ? " but NOT RECOGNISED" : "", s->kind, s->player, s->hidden, X(0,0), X(0,1), X(1,0), X(1,1), X(2,0), X(2,1), n_steps.load(), n_pieces.load(), n_ret.load(), n_unknown.load(), n_known.load(), n_fills.load(), wide() ? " (whole drawing)" : "", n_both.load(), n_lifted.load(), n_held.load(), g_msN ? g_ms / g_msN : 0.);
}
bool command(const char* c, const char* a) {
    if (!strcmp(c, "hudsort")) { sort = !a || !*a || atoi(a) != 0; g_logLift = g_logHeld = 40; BVR_LOG("[hud] sorting pieces %s", sort ? "on" : "off (markers are cut out of the page, as before)"); return true; }
    if (!strcmp(c, "reticle")) { way = a && *a ? atoi(a) : 2; BVR_LOG("[reticle] way %d", way.load()); return true; } if (!strcmp(c, "reticlewide")) { s_wide = a && *a ? atoi(a) : 1; return true; } if (!strcmp(c, "hudnear")) { s_near = a && *a ? atoi(a) : 120; return true; } if (!strcmp(c, "reticlesize")) { const float r = a ? float(atof(a)) : .05f; if (r > .005f && r < .4f) s_radius = r; return true; } return false;
}
}
