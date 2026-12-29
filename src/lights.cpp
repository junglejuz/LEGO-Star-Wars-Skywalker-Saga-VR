#include "lights.hpp"
#include "screenrect.hpp"
#include "core/util/log.h"
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <unordered_map>
namespace mod::lights {
bool on = true; std::atomic<int> rects{1};
namespace {
template <class T> T& fld(void* p, size_t o) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(p) + o); }
constexpr uintptr_t kLight = 0x1dd990, kShadow = 0x1da670;      // light -> its record for drawing (0x9c0 bytes); its shadow constants
using LightFn = uint8_t* (*)(void**, void*, void*, void*, void*, uint64_t);
using ShadowFn = void (*)(uint8_t*, uint8_t*, uint8_t*, void*, void*, void*, int);
LightFn o_light = nullptr; ShadowFn o_shadow = nullptr;
// what depends on the camera: place + direction, view + lens, screen rectangle, the six constants blocks' contents
constexpr struct { uint16_t a, b; } kSeen[] = {{0xa8, 0xd0}, {0x184, 0x204}, {0x430, 0x440}, {0x4a0, 0x5d0}, {0x5f0, 0x660}, {0x680, 0x900}, {0x920, 0x950}, {0x970, 0x980}, {0x9a0, 0x9c0}};
constexpr struct { uint16_t a, b; } kRest[] = {{0, 0xa8}, {0xd0, 0x184}, {0x204, 0x430}, {0x440, 0x480}};
constexpr uint16_t kHeads[] = {0x480, 0x5d0, 0x660, 0x900, 0x950, 0x980};
constexpr int kObjects = 8;
struct Work { uint8_t *c, *e[2], *flare[2]; int n[2]; float m[2][kObjects][16]; };   // m = the shadow cameras' "from this eye to the light" matrices
std::vector<Work> g_work; uint8_t* g_snap[2]{}; bool g_active = false;
std::atomic<uint32_t> n_lights{0}, n_words{0}, n_shadows{0}, n_lost{0}; std::atomic<float> g_ms{0}; LONGLONG g_ticks = 0;
std::atomic<uint32_t> n_shapes{0}, n_same{0}, n_checked{0}, n_small{0}, n_probes{0}, n_groups{0}; std::atomic<float> g_worst{0};
// ---- The rectangle of the picture a light (or a reflection box) is drawn in. The game works it out once, for the camera of the moment = our wide middle one, and
// cuts the light off at its edges: in an eye, whose lens is off-centre, the cut went right through the lit part. The shapes themselves are caught here and measured per eye.
constexpr uintptr_t kUpdate = 0x18a260, kBounds = 0x361ca00, kPort = 0x12a350, gCam = 0x5b65668;      // one light's update; corners + lens -> range on screen; the view's part of the target
using UpdateFn = void (*)(uint8_t*, void*, void*, void*); using BoundsFn = uint64_t (*)(const float*, uint64_t, const void*, uint32_t, const float*, const float*, float*, float*); using PortFn = void (*)(void*, float*, float*, float*, float*);
UpdateFn o_update = nullptr; BoundsFn o_bounds = nullptr; uint8_t* g_base = nullptr;
struct Shape { int n = 0; float c[4][8][3]; };
std::unordered_map<void*, Shape> g_shapes; SRWLOCK g_shapeLock = SRWLOCK_INIT; thread_local Shape* t_shape = nullptr;
uint64_t h_bounds(const float* v, uint64_t n, const void* idx, uint32_t tris, const float* world, const float* vp, float* lo, float* hi) {
    if (Shape* s = t_shape) { if (n == 8 && s->n >= 0 && s->n < 4) { for (int i = 0; i < 8; ++i) { float o[4]; srect::xf(v + i * 3, world, o); memcpy(s->c[s->n][i], o, 12); } ++s->n; } else s->n = -1; }   // -1 = not understood: whole picture
    return o_bounds(v, n, idx, tris, world, vp, lo, hi);
}
void h_update(uint8_t* inst, void* b, void* c, void* d) {
    Shape s; Shape* was = t_shape; t_shape = &s; o_update(inst, b, c, d); t_shape = was;
    AcquireSRWLockExclusive(&g_shapeLock); if (g_shapes.size() > 4096) g_shapes.clear(); g_shapes[inst] = s; ReleaseSRWLockExclusive(&g_shapeLock);
}
constexpr float kWhole[4] = {0, 0, 1, 1}, kMargin = .002f;
// false = the game does not limit this light either
bool light_rect(int type, uint8_t* inst, float radius, const Shape* s, const float* view, const float* lens, const float* port, float margin, float* out) {
    if (type == 3 || (type == 0 && (!s || !s->n))) return false;
    srect::Range r; const float nearW = srect::near_of(lens);
    if (type == 1 && radius > 0) { float m[4], c[8][3]; srect::xf(&fld<float>(inst, 0x50), view, m); for (int i = 0; i < 8; ++i) for (int k = 0; k < 3; ++k) c[i][k] = m[k] + (i >> k & 1 ? radius : -radius); srect::add(r, c, lens, nearW); }
    else if (type != 1 && s && s->n > 0) { float vp[16]; srect::mul(view, lens, vp); for (int i = 0; i < s->n; ++i) srect::add(r, s->c[i], vp, nearW); }
    else { memcpy(out, port, 16); return true; }
    srect::finish(r, port, margin, out); return true;
}
void check(const float* mine, const float* game) {               // same sums for the middle camera: do they give the game's own answer?
    const float m[4] = {mine[0], mine[1], mine[0] + mine[2], mine[1] + mine[3]}, g[4] = {game[0], game[1], game[0] + game[2], game[1] + game[3]}; float off = 0, inside = 0;
    for (int k = 0; k < 4; ++k) { const float d = k < 2 ? m[k] - g[k] : g[k] - m[k]; if (fabsf(d) > off) off = fabsf(d); if (d > inside) inside = d; }
    ++n_checked; if (off < .01f) ++n_same; if (inside > .01f) ++n_small; if (inside > g_worst) g_worst = inside;
}
LONGLONG now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

uint8_t* h_light(void** ref, void* view, void* inv, void* origin, void* lens, uint64_t flags) {
    if (!g_active || !ref || !*ref) return o_light(ref, view, inv, origin, lens, flags);
    const LONGLONG t0 = now(); Work w{};
    // the call empties the light's lists of things that cast shadows: only the game's own call (the last) may see them
    uint64_t* list[4]; uint64_t end[4]; for (int i = 0; i < 4; ++i) { list[i] = fld<uint64_t*>(*ref, 0x60 + i * 8); if (list[i]) { end[i] = list[i][1]; list[i][1] = list[i][0]; } }
    for (int e = 0; e < 2; ++e) {
        uint8_t* s = g_snap[e]; w.e[e] = o_light(ref, s + 0x660, s + 0x6a0, s + 0x6e0, s + 0x730, flags); if (!w.e[e]) continue;
        w.flare[e] = fld<uint8_t*>(w.e[e], 0x410);
        if (w.e[e][0x19]) { const int n = fld<int>(w.e[e], 0x424); w.n[e] = n < 0 ? 0 : n > kObjects ? kObjects : n; uint8_t** o = fld<uint8_t**>(w.e[e], 0x428); for (int i = 0; i < w.n[e]; ++i) memcpy(w.m[e][i], o[i] + 0x4298, 64); }
    }
    for (int i = 0; i < 4; ++i) if (list[i]) list[i][1] = end[i];
    g_ticks += now() - t0;
    w.c = o_light(ref, view, inv, origin, lens, flags);
    if (w.c && w.e[0] && w.e[1] && rects.load()) {
        const int type = fld<int>(w.c, 0); uint8_t* inst = static_cast<uint8_t*>(*ref); const float radius = fld<float>(w.c, 0x3d4); Shape s; bool have = false;
        AcquireSRWLockShared(&g_shapeLock); if (auto it = g_shapes.find(inst); it != g_shapes.end()) { s = it->second; have = true; } ReleaseSRWLockShared(&g_shapeLock);
        float port[4] = {0, 0, 1, 1}, out[4]; if (void* cam = *reinterpret_cast<void**>(g_base + gCam)) reinterpret_cast<PortFn>(g_base + kPort)(cam, port, port + 1, port + 2, port + 3);
        if (light_rect(type, inst, radius, have ? &s : nullptr, static_cast<float*>(view), static_cast<float*>(lens), port, 0, out)) {
            check(out, &fld<float>(w.c, 0x430)); if (have && s.n > 0) ++n_shapes;
            for (int e = 0; e < 2; ++e) { if (rects == 2) memcpy(out, port, 16); else light_rect(type, inst, radius, have ? &s : nullptr, &fld<float>(g_snap[e], 0x660), &fld<float>(g_snap[e], 0x730), port, kMargin, out); memcpy(w.e[e] + 0x430, out, 16); }
        }
    }
    if (w.c) { if (w.e[0] && w.e[1]) g_work.push_back(w); else ++n_lost; }
    return w.c;
}
void h_shadow(uint8_t* l, uint8_t* rec, uint8_t* light, void* view, void* inv, void* origin, int which) {
    if (g_active) for (auto& w : g_work) if (w.c == l) {
        { const int have = l[0x19] ? fld<int>(l, 0x424) : 0; for (int& k : w.n) if (k > have) k = have < 0 ? 0 : have; }
        const LONGLONG t0 = now(); uint8_t** o = fld<uint8_t**>(l, 0x428); float keep[kObjects][16], lens[16]; memcpy(lens, rec + 0xe08, 64); const int n = w.n[0] > w.n[1] ? w.n[0] : w.n[1]; for (int i = 0; i < n; ++i) memcpy(keep[i], o[i] + 0x4298, 64);
        for (int e = 0; e < 2; ++e) {
            for (auto& r : kRest) memcpy(w.e[e] + r.a, l + r.a, size_t(r.b - r.a));      // what the game decided since (shadow size and place in the shadow picture)
            for (int i = 0; i < w.n[e]; ++i) memcpy(o[i] + 0x4298, w.m[e][i], 64);
            uint8_t* s = g_snap[e]; memcpy(rec + 0xe08, s + 0x730, 64); o_shadow(w.e[e], rec, light, s + 0x660, s + 0x6a0, s + 0x6e0, which);
        }
        memcpy(rec + 0xe08, lens, 64); for (int i = 0; i < n; ++i) memcpy(o[i] + 0x4298, keep[i], 64);
        ++n_shadows; g_ticks += now() - t0; break;
    }
    o_shadow(l, rec, light, view, inv, origin, which);
}
}  // namespace
bool install(uint8_t* base) {
    g_base = base; static const uint8_t u[] = {0x48,0x8b,0xc4,0x53,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41}, c[] = {0x48,0x89,0x5c,0x24,0x18,0x55,0x56,0x41,0x54,0x41,0x55,0x41}, d[] = {0xf3,0x0f,0x10,0x41,0x44,0x0f,0x57,0xd2,0xf3,0x0f,0x59,0x81};
    void *pu = base + kUpdate, *pc = base + kBounds;
    if (memcmp(pu, u, sizeof u) || memcmp(pc, c, sizeof c) || memcmp(base + kPort, d, sizeof d)) { rects = 0; BVR_LOG("[lights] code differs: the lights keep the middle camera's rectangles"); }
    else { const bool ok = MH_CreateHook(pu, reinterpret_cast<void*>(&h_update), reinterpret_cast<void**>(&o_update)) == MH_OK && MH_CreateHook(pc, reinterpret_cast<void*>(&h_bounds), reinterpret_cast<void**>(&o_bounds)) == MH_OK && MH_EnableHook(pc) == MH_OK && MH_EnableHook(pu) == MH_OK; if (!ok) rects = 0; BVR_LOG("[lights] rectangles per eye: %s", ok ? "in" : "FAILED"); }
    static const uint8_t a[] = {0x48,0x8b,0xc4,0x4c,0x89,0x48,0x20,0x4c,0x89,0x40,0x18,0x48}, b[] = {0x48,0x8b,0xc4,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56};
    if (memcmp(base + kLight, a, sizeof a) || memcmp(base + kShadow, b, sizeof b)) { BVR_LOG("[lights] code differs: both eyes keep the shared lights"); return false; }
    void *p = base + kLight, *q = base + kShadow;
    const bool ok = MH_CreateHook(p, reinterpret_cast<void*>(&h_light), reinterpret_cast<void**>(&o_light)) == MH_OK && MH_CreateHook(q, reinterpret_cast<void*>(&h_shadow), reinterpret_cast<void**>(&o_shadow)) == MH_OK && MH_EnableHook(q) == MH_OK && MH_EnableHook(p) == MH_OK;
    BVR_LOG("[lights] lights per eye: %s", ok ? "in" : "FAILED"); return ok;
}
void begin(void* const snap[2]) { g_work.clear(); g_ticks = 0; g_snap[0] = static_cast<uint8_t*>(snap[0]); g_snap[1] = static_cast<uint8_t*>(snap[1]); g_active = on && o_light && o_shadow; }
namespace {
void groups(Fix& out, uint8_t* rec) {                            // lights that share one shadow picture: their common rectangle is the sum of the members'
    uint8_t** g = fld<uint8_t**>(rec, 0x9c8); const int n = fld<int>(rec, 0x9d0); if (!g || n <= 0 || n > 0x180) return;
    for (int i = 0; i < n; ++i) { uint8_t* q = g[i]; if (!q) continue; uint8_t** l = fld<uint8_t**>(q, 0); const int k = fld<int>(q, 8); if (!l || k <= 0 || k > 4096) continue;
        float r[2][4]; for (int e = 0; e < 2; ++e) { float a = 9, b = 9, c = -9, d = -9; for (int j = 0; j < k; ++j) { const float* f = &fld<float>(l[j], 0x430); for (auto& w : g_work) if (w.c == l[j]) { f = &fld<float>(w.e[e], 0x430); break; } a = f[0] < a ? f[0] : a; b = f[1] < b ? f[1] : b; c = f[0] + f[2] > c ? f[0] + f[2] : c; d = f[1] + f[3] > d ? f[1] + f[3] : d; } r[e][0] = a; r[e][1] = b; r[e][2] = c - a; r[e][3] = d - b; }
        for (int j = 0; j < 4; ++j) { uint32_t v[2]; memcpy(&v[0], &r[0][j], 4); memcpy(&v[1], &r[1][j], 4); out.words.push_back({q + 0x14 + j * 4, {v[0], v[1]}}); } ++n_groups; }
}
void probes(Fix& out, uint8_t* rec) {                            // boxes and balls whose stored surroundings show in floors and shiny bricks
    uint8_t** p = fld<uint8_t**>(rec, 0x9e0); const int n = fld<int>(rec, 0x9e8); const float* port = &fld<float>(rec, 0xe8); if (!p || n <= 0 || n > 4096) return;
    for (int i = 0; i < n; ++i) { uint8_t* q = p[i]; if (!q) continue; const int type = fld<int>(q, 0x40); if (type != 0 && type != 1 && type != 3) continue;     // 2 = everywhere
        const float* m = &fld<float>(q, 0x50); float c[8][3], R = 0; for (int k = 0; k < 3; ++k) { const float l = sqrtf(m[k*4]*m[k*4] + m[k*4+1]*m[k*4+1] + m[k*4+2]*m[k*4+2]); if (l > R) R = l; }
        for (int j = 0; j < 8; ++j) { const float s[3] = {j & 1 ? 1.f : -1.f, j & 2 ? 1.f : -1.f, j & 4 ? 1.f : -1.f}; if (type == 1) for (int k = 0; k < 3; ++k) c[j][k] = m[12+k] + s[k] * R; else { float o[4]; srect::xf(s, m, o); memcpy(c[j], o, 12); } }
        auto rect = [&](const float* view, const float* lens, float margin, float* o) { float vp[16]; srect::mul(view, lens, vp); srect::Range r; srect::add(r, c, vp, srect::near_of(lens)); srect::finish(r, port, margin, o); };
        float r[2][4], mid[4]; rect(&fld<float>(rec, 0xd88), &fld<float>(rec, 0xe08), 0, mid); check(mid, &fld<float>(q, 0xf4));
        for (int e = 0; e < 2; ++e) if (rects == 2) memcpy(r[e], port, 16); else rect(&fld<float>(g_snap[e], 0x660), &fld<float>(g_snap[e], 0x730), kMargin, r[e]);
        for (int j = 0; j < 4; ++j) { uint32_t v[2]; memcpy(&v[0], &r[0][j], 4); memcpy(&v[1], &r[1][j], 4); out.words.push_back({q + 0xf4 + j * 4, {v[0], v[1]}}); } ++n_probes; }
}
}
void end(Fix& out, void* record) {
    out.words.clear(); out.heads.clear(); if (!g_active) return; g_active = false; const LONGLONG t0 = now();
    for (auto& w : g_work) {
        for (auto& r : kSeen) for (size_t o = r.a; o < r.b; o += 4) { const uint32_t c = fld<uint32_t>(w.c, o), l = fld<uint32_t>(w.e[0], o), q = fld<uint32_t>(w.e[1], o); if (l != c || q != c) out.words.push_back({w.c + o, {l, q}}); }
        if (uint8_t* f = fld<uint8_t*>(w.c, 0x410); f && w.c[0x408] && w.e[0][0x408] && w.e[1][0x408] && w.flare[0] && w.flare[1]) for (size_t o = 4; o < 0x24; o += 4) { const uint32_t c = fld<uint32_t>(f, o), l = fld<uint32_t>(w.flare[0], o), q = fld<uint32_t>(w.flare[1], o); if (l != c || q != c) out.words.push_back({f + o, {l, q}}); }
        for (auto d : kHeads) out.heads.push_back({w.c + d + 8, {fld<uint64_t>(w.c, d + 8), fld<uint64_t>(w.c, d + 16)}});
    }
    if (record && rects.load()) { groups(out, static_cast<uint8_t*>(record)); probes(out, static_cast<uint8_t*>(record)); }
    n_lights = uint32_t(g_work.size()); n_words = uint32_t(out.words.size()); static LONGLONG hz = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f.QuadPart; }(); g_ms = float(g_ticks + now() - t0) * 1000.f / float(hz);
}
void put(const Fix& f, int eye) {
    for (auto& w : f.words) memcpy(w.at, &w.v[eye], 4);
    for (auto& h : f.heads) memcpy(h.at, h.v, 16);
}
void rect_line(char* b, size_t n) { snprintf(b, n, "rectangles %s: for the middle camera %u of %u agree with the game, %u smaller than the game's (worst %.3f); made for %u boxed lights, %u shadow groups, %u reflection shapes", rects == 0 ? "shared" : rects == 1 ? "per eye" : "whole picture", n_same.load(), n_checked.load(), n_small.load(), g_worst.load(), n_shapes.load(), n_groups.load(), n_probes.load()); }
void line(char* b, size_t n) { snprintf(b, n, "lights per eye %s: %u lights, %u values differ, %.2f ms; shadows made %u, lights only one eye has %u", on ? "on" : "off", n_lights.load(), n_words.load(), g_ms.load(), n_shadows.load(), n_lost.load()); }
}
