#include "markers.hpp"
#include "core/util/log.h"
#include <MinHook.h>
#include <windows.h>
#include <d3dcompiler.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
namespace mod::markers {
bool bars = true, edges = true; float barW = .085f, barH = .085f;   // enemies' health bars in the world; icons near the page's edge too; half a bar's cut-out, share of the HUD's width / height
float keep[4][4]{}; float cellSize = .11f; int show = 0; int mode = 1;   // mode 1 = the game's own icon list, 0 = ray-cast markers only
                                       // height of one cut-out, share of the 16:9 HUD's height (each side of the point); show 1 = coloured frames
namespace {
// UIMarkerRayCastSystem's step (306440): +48 first node, +50 end node, +58 count; node +8 next, +10 weak pointer to the marker; marker +3E0 = hidden, one bit per player.
constexpr uintptr_t kStep = 0x306440, kPlace = 0x2f5520;
using StepFn = void (*)(uint8_t*); using PlaceFn = uint64_t (*)(void*, float*);
StepFn o_step; PlaceFn f_place; std::mutex g_m; float g_at[32][3]; int g_n = 0; ULONGLONG g_when = 0; std::atomic<uint32_t> n_steps{0}, n_cut{0}, n_drawn{0}; int g_seen = 0, g_hidden = 0;
template <class T> T& f(void* p, size_t o) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(p) + o); }
void h_step(uint8_t* s) {
    o_step(s); ++n_steps; float at[32][3]; int n = 0, seen = 0, hid = 0; const uint32_t count = f<uint32_t>(s, 0x58);
    uint8_t *head = f<uint8_t*>(s, 0x48), *end = f<uint8_t*>(s, 0x50);
    if (head && end && count) { uint8_t* p = f<uint8_t*>(head, 8);
        for (uint32_t i = 0; i < count && i < 256 && p && p != end && n < 32; ++i, p = f<uint8_t*>(p, 8)) {
            void** w = f<void**>(p, 0x10); void* m = w ? *w : nullptr; if (!m) continue; ++seen; if (f<uint32_t>(m, 0x3e0) & 1) { ++hid; continue; }
            alignas(16) float v[4]; if (f_place(m, v) & 0xff) { memcpy(at[n++], v, 12); } } }
    std::lock_guard<std::mutex> l(g_m); memcpy(g_at, at, sizeof at); g_n = n; g_seen = seen; g_hidden = hid; g_when = GetTickCount64();
}
// UIMarkerSystem's step (2ef180, once per step): its map (+278 anchor, +280 first, +288 root) holds every marker of every kind. Map node: +0 right, +8 left, +20 marker, +28 its HUD icons:
// a second map (anchor at node+38, root at node+48) player -> icon at +30; an icon keeps weak pointers to its HUD variables: +58 position, +60 size, +70 distance, +78 / +80 shown on / off screen.
// A variable = object - 0x40; its number or switch sits at +128, a vector at +130.
constexpr uintptr_t kSys = 0x2ef180; StepFn o_sys; struct Icon { float p[4]; float dist, size; bool on, off; void* marker; }; constexpr int kIcons = 24; Icon g_icon[kIcons]; int g_seenIcons = 0; int g_icons = 0; ULONGLONG g_iconAt = 0; std::atomic<uint32_t> n_sys{0};
uint8_t* var(uint8_t* icon, size_t o) { void** w = f<void**>(icon, o); uint8_t* v = w ? static_cast<uint8_t*>(*w) : nullptr; return v ? v - 0x40 : nullptr; }
int walk(uint8_t* s, Icon* out) {                                          // our own reads only
    int n = 0, seen = 0; __try {
        uint8_t* st[64]; int d = 0; uint8_t* x = f<uint8_t*>(s, 0x288); int guard = 0;
        while ((x || d) && ++guard < 2000) {
            if (x) { if (d >= 64) break; st[d++] = x; x = f<uint8_t*>(x, 8); continue; }
            x = st[--d]; uint8_t *end = x + 0x38, *i = f<uint8_t*>(x, 0x48);
            while (i && i != end && f<int>(i, 0x20) != 0) i = f<int>(i, 0x20) < 0 ? f<uint8_t*>(i, 0) : f<uint8_t*>(i, 8);   // player 0
            if (i && i != end) { ++seen; uint8_t* k = i + 0x30; uint8_t *pos = var(k, 0x58), *di = var(k, 0x70), *sz = var(k, 0x60), *a = var(k, 0x78), *b = var(k, 0x80);
                const bool on = a && f<uint8_t>(a, 0x128), off = b && f<uint8_t>(b, 0x128); if (pos && (on || off) && n < kIcons) { Icon& c = out[n++]; memcpy(c.p, pos + 0x130, 16); c.dist = di ? f<float>(di, 0x128) : -1; c.size = sz ? f<float>(sz, 0x128) : -1; c.on = on; c.off = off; c.marker = f<void*>(x, 0x20); } }
            x = f<uint8_t*>(x, 0);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { n = 0; } g_seenIcons = seen; return n;
}
void h_sys(uint8_t* s) {
    o_sys(s); ++n_sys; auto* lock = &f<volatile LONG>(s, 0x258); Icon t[kIcons]; int n = -1;
    if (!(InterlockedExchangeAdd(lock, 4) & 3)) n = walk(s, t); InterlockedExchangeAdd(lock, -4);   // the game's own readers' lock
    if (n < 0) return; std::lock_guard<std::mutex> l(g_m); memcpy(g_icon, t, sizeof(Icon) * n); g_icons = n; g_iconAt = GetTickCount64();
}
// Enemies' health bars: HealthBarSystem's own step for one bar (7cc980; 8 bars a player, bar[0] -> weak pointer to its "active" switch). Inside it the enemy's place in the world
// goes to 12f7af0, which turns it into a place on the page: caught there. They are NOT in the marker list above; until 2026-12-26 a bar only got depth when it stood near an icon.
constexpr uintptr_t kBar = 0x7cc980, kToPage = 0x12f7af0; using BarFn = uint64_t (*)(void**, float, void*, uint32_t); using PageFn = float* (*)(float*, void*, void*, const float*); BarFn o_bar = nullptr; PageFn o_page = nullptr;
struct Bar { void* id; float world[3]; float x, y, dist; bool active, placed; ULONGLONG seen; }; Bar g_bar[8]; std::atomic<uint32_t> n_bars{0}; thread_local float t_world[3]; thread_local int t_inBar = 0;
constexpr ULONGLONG kFade = 700;                                           // a bar fades out after the switch goes off: it stays at its place meanwhile
float* h_page(float* out, void* cam, void* layer, const float* world) { if (t_inBar == 1 && world) { memcpy(t_world, world, 12); t_inBar = 2; } return o_page(out, cam, layer, world); }
bool bar_active(void** bar) { __try { void** w = static_cast<void**>(bar[0]); uint8_t* v = w ? static_cast<uint8_t*>(*w) : nullptr; return v && v[-0x40 + 0x128]; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }   // our own reads only
uint64_t h_bar(void** bar, float dt, void* sys, uint32_t player) {
    if (player) return o_bar(bar, dt, sys, player); t_inBar = 1; const uint64_t r = o_bar(bar, dt, sys, player); const bool got = t_inBar == 2; t_inBar = 0; const bool on = bar_active(bar); const ULONGLONG t = GetTickCount64();
    std::lock_guard<std::mutex> l(g_m); Bar* b = nullptr; for (auto& x : g_bar) if (x.id == bar) b = &x; if (!b) { if (!on) return r; for (auto& x : g_bar) if (!b || x.seen < b->seen) b = &x; *b = {}; b->id = bar; }
    b->active = on; if (on) { b->seen = t; if (got) { memcpy(b->world, t_world, 12); b->placed = false; ++n_bars; } } return r;
}
const char kHlsl[] = R"(
cbuffer C : register(b0) { float4 p[4]; float4 uv; float4 k; float4 cell[32]; float4 keep[4]; };
Texture2D t : register(t0); SamplerState s : register(s0);
struct V { float4 p : SV_Position; float2 q : TEXCOORD0; };
V vs(uint i : SV_VertexID) { V o; o.p = p[i]; o.q = float2(i & 1, i >> 1); return o; }
void spare(float2 w) { if (k.w > 0) for (int i = 0; i < 4; ++i) if (keep[i].z > 0) { float2 d = (w - keep[i].xy) / keep[i].zw; if (dot(d, d) < 1) discard; } }
float4 ps(V v) : SV_Target { float2 w = lerp(uv.xy, uv.zw, v.q); if (any(w < 0) || any(w > 1)) discard; spare(w);
    // where two cut-outs overlap, each point belongs to the marker it is nearest to: never drawn twice at two depths
    if (k.y > 0) { int me = int(k.z); float2 a = abs(w - cell[me].xy) / cell[me].zw; float mine = max(a.x, a.y); for (int i = 0; i < int(k.y); ++i) if (i != me) { float2 b = abs(w - cell[i].xy) / cell[i].zw; float o = max(b.x, b.y); if (o < mine || (o == mine && i < me)) discard; } }
    float4 c = t.Sample(s, w); if (k.x > 0 && (any(v.q < .02) || any(v.q > .98))) c = float4(1, 1, 0, 1); return c; }
float4 none(V v) : SV_Target { spare(lerp(uv.xy, uv.zw, v.q)); return 0; }
)";
struct Cb { float p[4][4], uv[4], k[4], cell[32][4], keep[4][4]; };
ID3D11VertexShader* g_vs; ID3D11PixelShader *g_ps, *g_none; ID3D11Buffer* g_cb; ID3D11SamplerState* g_smp; ID3D11BlendState *g_over, *g_set; ID3D11RasterizerState* g_rs; ID3D11DepthStencilState* g_ds;
ID3D11ShaderResourceView* g_src = nullptr; constexpr float kGrow = 1.8f; ID3D11DeviceContext* g_def; ID3D11Texture2D* g_copy; ID3D11ShaderResourceView* g_copySrv; D3D11_TEXTURE2D_DESC g_cd{}; bool g_bad = false;
struct Cell { float uv[4]; float hu, hv; bool on; } g_cell[32]; int g_cells = 0; float g_unit = 1;
bool make(ID3D11Device* d) {
    if (g_def) return true; if (g_bad) return false; g_bad = true; ID3DBlob *a = nullptr, *b = nullptr, *c = nullptr, *e = nullptr;
    auto comp = [&](const char* n, const char* t, ID3DBlob** o) { if (SUCCEEDED(D3DCompile(kHlsl, sizeof kHlsl - 1, "markers", nullptr, nullptr, n, t, 0, 0, o, &e))) return true; BVR_LOG("[markers] shader %s FAILED: %s", n, e ? (const char*)e->GetBufferPointer() : "?"); return false; };
    if (!comp("vs", "vs_5_0", &a) || !comp("ps", "ps_5_0", &b) || !comp("none", "ps_5_0", &c)) return false;
    d->CreateVertexShader(a->GetBufferPointer(), a->GetBufferSize(), nullptr, &g_vs); d->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_ps); d->CreatePixelShader(c->GetBufferPointer(), c->GetBufferSize(), nullptr, &g_none); a->Release(); b->Release(); c->Release();
    D3D11_BUFFER_DESC bd{sizeof(Cb), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0}; d->CreateBuffer(&bd, nullptr, &g_cb);
    D3D11_SAMPLER_DESC sd{}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD = D3D11_FLOAT32_MAX; d->CreateSamplerState(&sd, &g_smp);
    D3D11_BLEND_DESC l{}; auto& r = l.RenderTarget[0]; r.RenderTargetWriteMask = 15; d->CreateBlendState(&l, &g_set); r.BlendEnable = TRUE; r.SrcBlend = D3D11_BLEND_ONE; r.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; r.BlendOp = D3D11_BLEND_OP_ADD; r.SrcBlendAlpha = D3D11_BLEND_ZERO; r.DestBlendAlpha = D3D11_BLEND_ONE; r.BlendOpAlpha = D3D11_BLEND_OP_ADD; d->CreateBlendState(&l, &g_over);
    D3D11_RASTERIZER_DESC rd{}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE; d->CreateRasterizerState(&rd, &g_rs); D3D11_DEPTH_STENCIL_DESC zd{}; d->CreateDepthStencilState(&zd, &g_ds);
    d->CreateDeferredContext(0, &g_def); g_bad = !(g_vs && g_ps && g_none && g_cb && g_smp && g_set && g_over && g_rs && g_ds && g_def); BVR_LOG("[markers] drawing %s", g_bad ? "FAILED to start" : "ready"); return !g_bad;
}
void begin(ID3D11RenderTargetView* rt, uint32_t w, uint32_t h, ID3D11PixelShader* ps, ID3D11BlendState* bs, ID3D11ShaderResourceView* t) {
    g_def->ClearState(); D3D11_VIEWPORT v{0, 0, float(w), float(h), 0, 1}; g_def->RSSetViewports(1, &v); g_def->RSSetState(g_rs); g_def->OMSetDepthStencilState(g_ds, 0); const float z[4]{}; g_def->OMSetBlendState(bs, z, ~0u); g_def->OMSetRenderTargets(1, &rt, nullptr);
    g_def->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); g_def->VSSetShader(g_vs, nullptr, 0); g_def->PSSetShader(ps, nullptr, 0); g_def->VSSetConstantBuffers(0, 1, &g_cb); g_def->PSSetConstantBuffers(0, 1, &g_cb); g_def->PSSetSamplers(0, 1, &g_smp); if (t) g_def->PSSetShaderResources(0, 1, &t);
}
void quad(const Cb& c) { D3D11_MAPPED_SUBRESOURCE m; if (FAILED(g_def->Map(g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return; memcpy(m.pData, &c, sizeof c); g_def->Unmap(g_cb, 0); g_def->Draw(4, 0); }
void end(ID3D11DeviceContext* ctx) { ID3D11CommandList* l = nullptr; if (SUCCEEDED(g_def->FinishCommandList(FALSE, &l)) && l) { ctx->ExecuteCommandList(l, TRUE); l->Release(); } }   // TRUE: the game's own state comes back
}  // namespace
bool install(uint8_t* base) {
    static const uint8_t a[] = {0x4C,0x8B,0xDC,0x55,0x48,0x81,0xEC,0xC0}, b[] = {0x40,0x53,0x48,0x83,0xEC,0x20,0x80,0xB9};
    if (memcmp(base + kStep, a, sizeof a) || memcmp(base + kPlace, b, sizeof b)) { BVR_LOG("[markers] NOT installed: other game version"); return false; }
    f_place = reinterpret_cast<PlaceFn>(base + kPlace); void* t = base + kStep; const bool ok = MH_CreateHook(t, reinterpret_cast<void*>(&h_step), reinterpret_cast<void**>(&o_step)) == MH_OK && MH_EnableHook(t) == MH_OK;
    BVR_LOG("[markers] position hook %s", ok ? "in" : "FAILED");
    static const uint8_t c[] = {0x4C,0x8B,0xDC,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x83,0xEC,0x60}; t = base + kSys; const bool two = !memcmp(t, c, sizeof c) && MH_CreateHook(t, reinterpret_cast<void*>(&h_sys), reinterpret_cast<void**>(&o_sys)) == MH_OK && MH_EnableHook(t) == MH_OK;
    BVR_LOG("[markers] icon list hook %s", two ? "in" : "FAILED");
    static const uint8_t e[] = {0x48,0x8B,0xC4,0x44,0x89,0x48,0x20,0x4C,0x89,0x40,0x18,0x55}, g[] = {0x48,0x89,0x5C,0x24,0x10,0x56,0x48,0x83,0xEC,0x50,0x48,0x8B}; void *q = base + kToPage, *h = base + kBar;
    const bool three = !memcmp(h, e, sizeof e) && !memcmp(q, g, sizeof g) && MH_CreateHook(q, reinterpret_cast<void*>(&h_page), reinterpret_cast<void**>(&o_page)) == MH_OK && MH_CreateHook(h, reinterpret_cast<void*>(&h_bar), reinterpret_cast<void**>(&o_bar)) == MH_OK && MH_EnableHook(q) == MH_OK && MH_EnableHook(h) == MH_OK;
    BVR_LOG("[markers] health bar hook %s", three ? "in" : "FAILED"); return ok || two || three;
}
void take(Set& s, const float* rows, float fovV, float shape) {
    memcpy(s.rows, rows, 64); s.tanY = tanf(fovV * .5f); s.tanX = shape > .01f ? s.tanY / shape : s.tanY * 16.f / 9.f;
    std::lock_guard<std::mutex> l(g_m); s.n = s.nOff = 0;
    if (mode == 0) { s.n = GetTickCount64() - g_when < 500 ? g_n : 0; memcpy(s.at, g_at, sizeof g_at); memset(s.bar, 0, sizeof s.bar); }
    else if (GetTickCount64() - g_iconAt < 500) for (int i = 0; i < g_icons && s.n < 32; ++i) {
        const Icon& k = g_icon[i]; if (!k.on) { if (k.off && s.nOff < 24) { s.off[s.nOff][0] = k.p[0] / 1920.f; s.off[s.nOff++][1] = k.p[1] / 1080.f; } continue; } float* o = s.at[s.n];
        {                                                                  // a place on a 1920 x 1080 page, counted from the lower left, and how far it is (LIVE (sim) 2026-12-25: fits the "!" icon to 1 pixel)
            const float x = k.p[0] / 960.f - 1, y = k.p[1] / 540.f - 1, tx = x * s.tanX, ty = y * s.tanY, d = (k.dist > .1f ? k.dist : 10.f) / sqrtf(1 + tx * tx + ty * ty);
            for (int j = 0; j < 3; ++j) o[j] = rows[12 + j] + d * (rows[8 + j] + rows[j] * tx + rows[4 + j] * ty);
        }
        s.bar[s.n++] = false;
    }
    if (bars) for (Bar& b : g_bar) {
        if (!b.id || s.n >= 32 || GetTickCount64() - b.seen > kFade) continue; float* o = s.at[s.n];
        if (b.active) { memcpy(o, b.world, 12); const float x = o[0] - rows[12], y = o[1] - rows[13], z = o[2] - rows[14], cz = x*rows[8] + y*rows[9] + z*rows[10]; b.placed = cz > .05f; if (!b.placed) continue;
            b.x = (x*rows[0] + y*rows[1] + z*rows[2]) / cz; b.y = (x*rows[4] + y*rows[5] + z*rows[6]) / cz; b.dist = cz; }
        else { if (!b.placed) continue; for (int j = 0; j < 3; ++j) o[j] = rows[12 + j] + b.dist * (rows[8 + j] + rows[j] * b.x + rows[4 + j] * b.y); }     // fading out: the game leaves it at its last place on the page
        s.bar[s.n++] = true;
    }
    s.ok = s.n > 0;
}
void dump() {
    std::lock_guard<std::mutex> l(g_m); BVR_LOG("[markers] icon list: %u steps, %d icons, %d of them shown", n_sys.load(), g_seenIcons, g_icons);
    for (int i = 0; i < g_icons; ++i) { const Icon& k = g_icon[i]; BVR_LOG("[markers]  %d %p at %.3f %.3f %.3f %.3f  distance %.2f size %.3f on %d off %d", i, k.marker, k.p[0], k.p[1], k.p[2], k.p[3], k.dist, k.size, k.on, k.off); }
    for (const Bar& b : g_bar) if (b.id) BVR_LOG("[markers]  health bar %p active %d, seen %llu ms ago, world %.2f %.2f %.2f, page slope %.3f %.3f, distance %.2f", b.id, b.active, GetTickCount64() - b.seen, b.world[0], b.world[1], b.world[2], b.x, b.y, b.dist);
}
static int layout(const Set& s, uint32_t w, uint32_t h, Cell* to) {
    const float band = float(w) * .5625f / float(h); const float* r = s.rows; int n = 0;   // the HUD is a 16:9 band in the middle of its layer
    for (int i = 0; i < s.n; ++i) {
        const float hv = (s.bar[i] ? barH : cellSize) * band, hu = s.bar[i] ? barW : cellSize * .5625f; Cell& c = to[i]; c.on = false; n = i + 1; const float x = s.at[i][0] - r[12], y = s.at[i][1] - r[13], z = s.at[i][2] - r[14];
        const float cx = x*r[0] + y*r[1] + z*r[2], cy = x*r[4] + y*r[5] + z*r[6], cz = x*r[8] + y*r[9] + z*r[10]; if (cz < .05f) continue;
        const float u = .5f + .5f * cx / (cz * s.tanX), v = .5f - .5f * band * cy / (cz * s.tanY); const float in = edges ? -.5f : .5f; if (u < hu * in || u > 1 - hu * in || v < .5f - band * .5f + hv * in || v > .5f + band * .5f - hv * in) continue;   // off the page = nothing to cut out
        c = {{u - hu, v - hv, u + hu, v + hv}, hu, hv, true};
    }
    return n;
}
int anchors(const Set& s, uint32_t w, uint32_t h, Anchor* out, int max) {
    const float band = float(w) * .5625f / float(h); int k = 0; Cell t[32]; const int n = s.ok ? layout(s, w, h, t) : 0;
    for (int i = 0; i < n && k < max; ++i) if (t[i].on) out[k++] = {(t[i].uv[0] + t[i].uv[2]) * .5f, (t[i].uv[1] + t[i].uv[3]) * .5f, s.bar[i] ? .05f : .04f, (s.bar[i] ? .10f : .08f) * band, false, s.bar[i]};
    for (int i = 0; i < s.nOff && k < max; ++i) out[k++] = {s.off[i][0], .5f - band * (s.off[i][1] - .5f), .004f, .012f * band, true, false};
    return k;
}
int cells(const Set& s, uint32_t w, uint32_t h, float (*out)[4]) { if (!s.ok) return 0; Cell t[32]; const int n = layout(s, w, h, t); int k = 0; for (int i = 0; i < n; ++i) if (t[i].on) { float* o = out[k++]; o[0] = (t[i].uv[0] + t[i].uv[2]) * .5f; o[1] = (t[i].uv[1] + t[i].uv[3]) * .5f; o[2] = t[i].hu; o[3] = t[i].hv; } return k; }
void lift(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* hud, ID3D11RenderTargetView* rtv, const Set& s, ID3D11ShaderResourceView* own, bool sorted) {
    g_cells = 0; g_src = nullptr; if (!s.ok || (sorted && !own) || !make(dev)) return; D3D11_TEXTURE2D_DESC d; hud->GetDesc(&d);
    if (sorted) {                                                          // only markers lie on that layer: the cards can be larger, so nothing that sticks out of a marker is lost
        g_src = own; g_unit = float(d.Height) / float(d.Width); g_cells = layout(s, d.Width, d.Height, g_cell);
        for (int i = 0; i < g_cells; ++i) if (g_cell[i].on) { Cell& c = g_cell[i]; const float u = (c.uv[0] + c.uv[2]) * .5f, v = (c.uv[1] + c.uv[3]) * .5f; c.hu *= kGrow; c.hv *= kGrow; c.uv[0] = u - c.hu; c.uv[1] = v - c.hv; c.uv[2] = u + c.hu; c.uv[3] = v + c.hv; }
        return;
    }
    if (!g_copy || g_cd.Width != d.Width || g_cd.Height != d.Height || g_cd.Format != d.Format) {
        if (g_copySrv) g_copySrv->Release(); if (g_copy) g_copy->Release(); g_copySrv = nullptr; g_copy = nullptr; g_cd = d; D3D11_TEXTURE2D_DESC c = d; c.BindFlags = D3D11_BIND_SHADER_RESOURCE; c.MiscFlags = 0;
        if (FAILED(dev->CreateTexture2D(&c, nullptr, &g_copy))) { g_copy = nullptr; return; }
        D3D11_SHADER_RESOURCE_VIEW_DESC v{}; v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; v.Texture2D.MipLevels = 1; v.Format = d.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ? DXGI_FORMAT_R8G8B8A8_UNORM : d.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS ? DXGI_FORMAT_B8G8R8A8_UNORM : d.Format; dev->CreateShaderResourceView(g_copy, &v, &g_copySrv);
    }
    g_cells = layout(s, d.Width, d.Height, g_cell);
    ctx->CopyResource(g_copy, hud); begin(rtv, d.Width, d.Height, g_none, g_set, nullptr); int cut = 0; g_unit = float(d.Height) / float(d.Width);
    for (int i = 0; i < g_cells; ++i) if (g_cell[i].on) { Cb c{}; const float* q = g_cell[i].uv; for (int k = 0; k < 4; ++k) { c.p[k][0] = ((k & 1) ? q[2] : q[0]) * 2 - 1; c.p[k][1] = 1 - ((k >> 1) ? q[3] : q[1]) * 2; c.p[k][3] = 1; } memcpy(c.uv, q, 16); c.k[3] = 1; memcpy(c.keep, keep, sizeof keep); quad(c); ++cut; }
    end(ctx); n_cut += cut; g_src = g_copySrv;
}
void page(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* eye, uint32_t w, uint32_t h, const mod::EyeCam& cam, ID3D11ShaderResourceView* hud, float band, const Page& g) {
    ID3D11Device* dev = nullptr; ctx->GetDevice(&dev); const bool ok = make(dev); dev->Release(); if (!ok || !g.ok || !hud) return;
    const float *V = cam.view, *P = cam.projPlain; Cb k{}; k.uv[0] = 0; k.uv[2] = 1; k.uv[1] = .5f - band * .5f; k.uv[3] = .5f + band * .5f;
    for (int j = 0; j < 4; ++j) {
        const float sx = (j & 1) ? 1.f : -1.f, sy = (j >> 1) ? -1.f : 1.f; float p[4], e[4], q[4]; for (int n = 0; n < 3; ++n) p[n] = g.at[n] + g.right[n] * sx + g.up[n] * sy; p[3] = 1;
        for (int n = 0; n < 4; ++n) e[n] = p[0]*V[n] + p[1]*V[4+n] + p[2]*V[8+n] + p[3]*V[12+n]; for (int n = 0; n < 4; ++n) q[n] = e[0]*P[n] + e[1]*P[4+n] + e[2]*P[8+n] + e[3]*P[12+n];
        k.p[j][0] = q[0]; k.p[j][1] = q[1]; k.p[j][2] = q[3] * .5f; k.p[j][3] = q[3];          // z = w/2: a corner behind the eye is clipped, not dropped
    }
    begin(eye, w, h, g_ps, g_over, hud); quad(k); end(ctx);
}
void draw(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* eye, uint32_t w, uint32_t h, const mod::EyeCam& cam, const Set& s, float wide) {
    if (!s.ok || !g_cells || !g_def || !g_src) return; begin(eye, w, h, g_ps, g_over, g_src); const float *V = cam.view, *P = cam.projPlain, *r = s.rows; float cells[32][4]; for (int i = 0; i < 32; ++i) { const Cell& c = g_cell[i]; const bool on = i < g_cells && c.on; cells[i][0] = on ? (c.uv[0] + c.uv[2]) * .5f : -99; cells[i][1] = on ? (c.uv[1] + c.uv[3]) * .5f : -99; cells[i][2] = on ? c.hu : .01f; cells[i][3] = on ? c.hv : .01f; }
    for (int i = 0; i < g_cells && i < s.n; ++i) {
        const Cell& c = g_cell[i]; if (!c.on) continue; const float *a = s.at[i]; const float dx = a[0] - r[12], dy = a[1] - r[13], dz = a[2] - r[14], dist = sqrtf(dx*dx + dy*dy + dz*dz), flat = sqrtf(dx*dx + dz*dz); if (dist < .1f || flat < 1e-3f) continue;
        const float R[3] = {dz / flat, 0, -dx / flat}, hx = dist * wide * c.hu, hy = dist * wide * c.hv * g_unit;   // upright card facing the game's camera, never the head; as big as it was on the HUD
        Cb k{}; bool ok = true;
        for (int j = 0; j < 4; ++j) {
            const float sx = (j & 1) ? hx : -hx, sy = (j >> 1) ? -hy : hy; const float p[4] = {a[0] + R[0]*sx, a[1] + sy, a[2] + R[2]*sx, 1}; float e[4], q[4];
            for (int n = 0; n < 4; ++n) e[n] = p[0]*V[n] + p[1]*V[4+n] + p[2]*V[8+n] + p[3]*V[12+n]; for (int n = 0; n < 4; ++n) q[n] = e[0]*P[n] + e[1]*P[4+n] + e[2]*P[8+n] + e[3]*P[12+n];
            if (q[3] < .05f) ok = false; k.p[j][0] = q[0]; k.p[j][1] = q[1]; k.p[j][2] = 0; k.p[j][3] = q[3];
        }
        if (!ok) continue; memcpy(k.uv, c.uv, 16); k.k[0] = float(show); k.k[1] = float(g_cells); k.k[2] = float(i); k.k[3] = 1; memcpy(k.keep, keep, sizeof keep); memcpy(k.cell, cells, sizeof cells); quad(k); ++n_drawn;
    }
    end(ctx);
}
const char* line() { static char b[200]; std::lock_guard<std::mutex> l(g_m); int nb = 0; for (auto& x : g_bar) nb += x.id && x.active; snprintf(b, sizeof b, "health bars %d now, %u placed; steps %u, now %d (%d hidden, %d placed), cut %u, drawn %u%s", nb, n_bars.load(), n_steps.load(), g_seen, g_hidden, g_n, n_cut.load(), n_drawn.load(), g_bad ? " FAILED" : ""); return b; }
}
