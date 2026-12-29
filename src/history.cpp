#include "history.hpp"
#include "reticle.hpp"
#include "core/util/log.h"
#include "core/gfx/gfx_hud.h"
#include <d3d11_1.h>
#include <atomic>
#include <cstdio>
namespace mod::history {
bool twins = true, sharedExposure = true;
namespace {
template <class T> void drop(T*& p) { if (p) { p->Release(); p = nullptr; } }
struct Twin { ID3D11Texture2D* t = nullptr; ID3D11ShaderResourceView* srv = nullptr; D3D11_TEXTURE2D_DESC d{}; uint32_t frame = 0; bool ok = false; } g_taa[2];
Twin g_expo; Twin g_zero;
int g_probed[2]{}; int g_eye = -1; bool g_last = false, g_quiet = false; uint32_t g_frame = 0; ID3D11Texture2D* g_motion = nullptr;
enum { kNone, kTaa, kExpo } g_after = kNone; ID3D11ShaderResourceView* g_keep[2]{};
std::atomic<uint32_t> n_taa{0}, n_expo{0}, n_first{0}, n_motion{0};
ID3D11Texture2D* tex_of(ID3D11View* v) { if (!v) return nullptr; ID3D11Resource* r = nullptr; v->GetResource(&r); ID3D11Texture2D* t = nullptr; if (r) { r->QueryInterface(&t); r->Release(); } return t; }
bool make(ID3D11DeviceContext* c, Twin& w, D3D11_TEXTURE2D_DESC d, DXGI_FORMAT view) {
    if (w.t && w.d.Width == d.Width && w.d.Height == d.Height && w.d.Format == d.Format) return true;
    drop(w.srv); drop(w.t); w.ok = false; w.d = d; d.MipLevels = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE; d.MiscFlags = 0;
    ID3D11Device* dev = nullptr; c->GetDevice(&dev); D3D11_SHADER_RESOURCE_VIEW_DESC s{}; s.Format = view; s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; s.Texture2D.MipLevels = 1;
    const bool ok = SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &w.t)) && SUCCEEDED(dev->CreateShaderResourceView(w.t, &s, &w.srv)); dev->Release();
    BVR_LOG("[history] own copy %ux%u format %d%s", d.Width, d.Height, int(d.Format), ok ? "" : " FAILED"); return ok;
}
}  // namespace
void begin_pass(int eye, bool last, uint32_t frame, bool quiet) { g_eye = eye; g_last = last; g_frame = frame; g_quiet = quiet; if (eye == 0 && probe) { static int tries = 0; if ((g_probed[0] && g_probed[1]) || ++tries > 30) { probe = 0; tries = 0; } g_probed[0] = g_probed[1] = 0; } drop(g_motion); g_after = kNone; }
void end_pass() { g_eye = -1; }
ID3D11Texture2D* motion() { return g_motion; }
uint32_t n_draws = 0; bool onHud = false; int probe = 0, objPrev = 0x1030, hudProbe = 0; bool onMotion = false; uint32_t n_objects = 0; const unsigned char* block = nullptr;
namespace {

void look(ID3D11DeviceContext* c, unsigned vertices) {
    const bool mv = vertices != 3 && onMotion;
    if (!mv || vertices == 3) return; if (++g_probed[g_eye] > probe) return;
    ID3D11Buffer* b[6]{}; UINT first[6]{}, num[6]{}; ID3D11DeviceContext1* c1 = nullptr; c->QueryInterface(&c1); if (c1) { c1->VSGetConstantBuffers1(0, 6, b, first, num); c1->Release(); } else c->VSGetConstantBuffers(0, 6, b);
    for (int i = 0; i < 6; ++i) if (b[i]) {
        D3D11_BUFFER_DESC d; b[i]->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0; ID3D11Device* dev = nullptr; c->GetDevice(&dev); ID3D11Buffer* s = nullptr; dev->CreateBuffer(&d, nullptr, &s); dev->Release();
        if (s) { c->CopyResource(s, b[i]); D3D11_MAPPED_SUBRESOURCE m; if (SUCCEEDED(c->Map(s, 0, D3D11_MAP_READ, 0, &m))) {
            const float* f = reinterpret_cast<const float*>(static_cast<char*>(m.pData) + size_t(first[i]) * 16); const size_t have = (d.ByteWidth - size_t(first[i]) * 16) / 4; const size_t from = i == 0 ? 48 : 0, to = i == 0 ? 80 : i == 1 ? 16 : i == 2 ? 24 : 32;
            char t[900]; int at = 0; for (size_t k = from; k < to && k < have; ++k) at += snprintf(t + at, sizeof t - at, "%s%.5g", k % 4 ? " " : " | ", f[k]); BVR_LOG("[probe] eye %d draw %d (%u) cb%d %p first %u size %u:%s", g_eye, g_probed[g_eye], vertices, i, b[i], first[i], d.ByteWidth, t); c->Unmap(s, 0); } s->Release(); }
        b[i]->Release();
    }
}
// Moving things: their "camera one frame ago" (vertex constants 3) from our own block.
ID3D11Buffer *g_own = nullptr, *g_old = nullptr; UINT g_first = 0, g_num = 0; bool g_objSet = false;
void obj_before(ID3D11DeviceContext* c, unsigned vertices) {
    if (vertices == 3 || !block) return;
    if (!onMotion) return;
    ID3D11DeviceContext1* c1 = nullptr; c->QueryInterface(&c1); if (!c1) return; c1->VSGetConstantBuffers1(3, 1, &g_old, &g_first, &g_num); c1->Release(); if (!g_old) return;
    if (!g_own) { D3D11_BUFFER_DESC d{256, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0}; ID3D11Device* dev = nullptr; c->GetDevice(&dev); dev->CreateBuffer(&d, nullptr, &g_own); dev->Release(); if (!g_own) { drop(g_old); return; } }
    static uint32_t upFrame = ~0u; static int upEye = -1, upWhat = 0; ++n_objects;
    if (upFrame != g_frame || upEye != g_eye || upWhat != objPrev) { upFrame = g_frame; upEye = g_eye; upWhat = objPrev; float v[64]{}; const float* f = reinterpret_cast<const float*>(block + (objPrev < 0 ? -objPrev : objPrev) - 0xd88); for (int i = 0; i < 16; ++i) v[i] = objPrev < 0 ? f[(i % 4) * 4 + i / 4] : f[i];
    c->UpdateSubresource(g_own, 0, nullptr, v, 0, 0); } c->VSSetConstantBuffers(3, 1, &g_own); g_objSet = true;
}
void obj_after(ID3D11DeviceContext* c) { if (!g_objSet) return; g_objSet = false; ID3D11DeviceContext1* c1 = nullptr; c->QueryInterface(&c1); if (c1) { c1->VSSetConstantBuffers1(3, 1, &g_old, &g_first, &g_num); c1->Release(); } drop(g_old); }
struct Sub { ID3D11BlendState *game, *mine; } g_sub[48]; int g_subs = 0; ID3D11BlendState* g_back = nullptr; float g_factor[4]; UINT g_mask = 0; bool g_swapped = false;
// The game's screen never needed a right alpha. Same colours, but alpha: covering pieces cover, added light covers nothing, everything else leaves it alone.
ID3D11BlendState* substitute(ID3D11DeviceContext* c, ID3D11BlendState* b) {
    for (int i = 0; i < g_subs; ++i) if (g_sub[i].game == b) return g_sub[i].mine; if (g_subs == 48) return nullptr;
    D3D11_BLEND_DESC d; b->GetDesc(&d); auto& r = d.RenderTarget[0]; const auto was = r; ID3D11BlendState* m = nullptr;
    if (r.BlendEnable && (r.RenderTargetWriteMask & 7)) {
        r.BlendOpAlpha = D3D11_BLEND_OP_ADD; r.RenderTargetWriteMask |= 8;
        if (r.DestBlend == D3D11_BLEND_INV_SRC_ALPHA) { r.SrcBlendAlpha = D3D11_BLEND_ONE; r.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; } else { r.SrcBlendAlpha = D3D11_BLEND_ZERO; r.DestBlendAlpha = D3D11_BLEND_ONE; }
        ID3D11Device* dev = nullptr; c->GetDevice(&dev); dev->CreateBlendState(&d, &m); dev->Release();
    }
    BVR_LOG("[hud] blend %d: on %d colour %d %d op %d, alpha %d %d op %d, writes %X%s", g_subs, was.BlendEnable, was.SrcBlend, was.DestBlend, was.BlendOp, was.SrcBlendAlpha, was.DestBlendAlpha, was.BlendOpAlpha, was.RenderTargetWriteMask, m ? " -> own alpha rule" : "");
    b->AddRef(); g_sub[g_subs++] = {b, m}; return m;
}
// test: every piece of the HUD - how it is blended, masked and which picture it shows
void hud_look(ID3D11DeviceContext* c, unsigned vertices) {
    static int n = 0; --hudProbe; ++n; ID3D11BlendState* b = nullptr; float f[4]; UINT m = 0; c->OMGetBlendState(&b, f, &m); D3D11_BLEND_DESC bd{}; if (b) { b->GetDesc(&bd); b->Release(); } const auto& r = bd.RenderTarget[0];
    ID3D11DepthStencilState* z = nullptr; UINT ref = 0; c->OMGetDepthStencilState(&z, &ref); D3D11_DEPTH_STENCIL_DESC zd{}; if (z) { z->GetDesc(&zd); z->Release(); }
    ID3D11RasterizerState* rs = nullptr; c->RSGetState(&rs); D3D11_RASTERIZER_DESC rd{}; if (rs) { rs->GetDesc(&rd); rs->Release(); } D3D11_RECT sc[1]{}; UINT ns = 1; c->RSGetScissorRects(&ns, sc); D3D11_VIEWPORT vp{}; UINT nv = 1; c->RSGetViewports(&nv, &vp);
    char t[400]; int at = 0; ID3D11ShaderResourceView* s[4]{}; c->PSGetShaderResources(0, 4, s);
    for (int i = 0; i < 4; ++i) if (s[i]) { ID3D11Texture2D* x = tex_of(s[i]); D3D11_SHADER_RESOURCE_VIEW_DESC sd; s[i]->GetDesc(&sd); if (x) { D3D11_TEXTURE2D_DESC d; x->GetDesc(&d); at += snprintf(t + at, sizeof t - at, " t%d %ux%u f%d bind %X", i, d.Width, d.Height, int(sd.Format), d.BindFlags);
        const bool rgba = d.Format == DXGI_FORMAT_R8G8B8A8_UNORM || d.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || d.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || d.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS;
        if (rgba && d.Width <= 2048 && d.Height <= 2048 && d.SampleDesc.Count == 1) { wchar_t w[300]; swprintf_s(w, L"%s\\hudpiece_%02d_t%d.bmp", bvr::log::data_dir(), n, i); bvr::gfx_hud::save_texture_bmp(c, x, w); } x->Release(); } s[i]->Release(); }
    BVR_LOG("[hud] piece %d: %u corners, blend %s on %d colour %d %d alpha %d %d writes %X mask %X | depth %d write %d func %d stencil %d ref %u func %d pass %d | scissor %d %ld %ld %ld %ld view %.0f %.0f %.0f %.0f |%s", n, vertices, b ? "set" : "NONE", r.BlendEnable, r.SrcBlend, r.DestBlend, r.SrcBlendAlpha, r.DestBlendAlpha, r.RenderTargetWriteMask, m,
        zd.DepthEnable, zd.DepthWriteMask, zd.DepthFunc, zd.StencilEnable, ref, zd.FrontFace.StencilFunc, zd.FrontFace.StencilPassOp, rd.ScissorEnable, sc[0].left, sc[0].top, sc[0].right, sc[0].bottom, vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height, at ? t : " no picture");
}
void hud_before(ID3D11DeviceContext* c) {
    ID3D11BlendState* b = nullptr; c->OMGetBlendState(&b, g_factor, &g_mask); if (!b) { static int k = 0; if (k++ < 3) BVR_LOG("[hud] a piece drawn with no blending"); return; }
    if (ID3D11BlendState* m = substitute(c, b)) { c->OMSetBlendState(m, g_factor, g_mask); g_back = b; g_swapped = true; } else b->Release();
}
void hud_after(ID3D11DeviceContext* c) { if (g_swapped) { g_swapped = false; c->OMSetBlendState(g_back, g_factor, g_mask); drop(g_back); } }
}
bool watch = false; uint32_t n_watched = 0; uint32_t smoothings() { return n_taa.load(); }
namespace { void spot(ID3D11DeviceContext* c) {
    ID3D11ShaderResourceView* s[3]{}; c->PSGetShaderResources(0, 3, s);
    if (s[0] && s[1] && s[2]) { D3D11_SHADER_RESOURCE_VIEW_DESC a; s[0]->GetDesc(&a); if (a.Format == DXGI_FORMAT_R16G16_SNORM && a.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D) {
        UINT w[3]{}; for (int i = 0; i < 3; ++i) if (ID3D11Texture2D* t = tex_of(s[i])) { D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); w[i] = d.Width; t->Release(); } if (w[0] >= 256 && w[0] == w[1] && w[0] == w[2]) ++n_watched; } }
    for (auto* x : s) if (x) x->Release();
} }
bool before_draw(ID3D11DeviceContext* c, unsigned vertices) {
    if (watch && g_eye < 0 && vertices == 3) spot(c);
    ++n_draws; g_after = kNone; if (onHud) { if (hudProbe > 0) hud_look(c, vertices); hud_before(c); reticle::before(c, vertices); } if (probe && g_eye >= 0) look(c, vertices); if (objPrev && g_eye >= 0) obj_before(c, vertices); if (g_eye < 0 || vertices != 3) return false;
    ID3D11RenderTargetView* rt = nullptr; c->OMGetRenderTargets(1, &rt, nullptr); if (!rt) return false;
    D3D11_RENDER_TARGET_VIEW_DESC rd; rt->GetDesc(&rd); ID3D11Texture2D* out = tex_of(rt); rt->Release(); if (!out) return false;
    struct Hold { ID3D11Texture2D* t; ~Hold() { t->Release(); } } hold{out}; D3D11_TEXTURE2D_DESC od; out->GetDesc(&od);
    if (od.Width == 2 && od.Height == 1) { g_after = kExpo; return false; }
    if (od.Width < 256) return false;
    if (rd.Format == DXGI_FORMAT_R16G16_SNORM && !g_motion) {              // the game's movement picture starts with a full-screen draw from depth (moving things are drawn over it next)
        ID3D11ShaderResourceView* z = nullptr; c->PSGetShaderResources(0, 1, &z); D3D11_SHADER_RESOURCE_VIEW_DESC zd{}; if (z) { z->GetDesc(&zd); z->Release(); }
        if (zd.Format == DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS) { g_motion = out; g_motion->AddRef(); ++n_motion; }
        return false;
    }
    ID3D11ShaderResourceView* s[3]{}; c->PSGetShaderResources(0, 3, s);
    if (s[0] && s[1] && s[2]) {                                            // smoothing: motion (SNORM pair), this frame, last frame
        D3D11_SHADER_RESOURCE_VIEW_DESC a, b; s[0]->GetDesc(&a); s[2]->GetDesc(&b);
        ID3D11Texture2D *m = tex_of(s[0]), *cur = tex_of(s[1]), *prev = tex_of(s[2]); D3D11_TEXTURE2D_DESC md{}, cd{}, pd{}; if (m) m->GetDesc(&md); if (cur) cur->GetDesc(&cd); if (prev) prev->GetDesc(&pd);
        if (a.Format == DXGI_FORMAT_R16G16_SNORM && md.Width == od.Width && cd.Width == od.Width && pd.Width == od.Width && pd.Height == od.Height && cur != prev) {
            ++n_taa; g_after = kTaa; g_keep[0] = s[0]; g_keep[1] = s[2]; s[0]->AddRef(); s[2]->AddRef(); drop(g_motion); g_motion = m; if (m) m->AddRef();
            Twin& w = g_taa[g_eye];
            if (g_quiet) {                                                 // "last frame" = this frame, no motion: the picture passes through
                if (make(c, g_zero, md, DXGI_FORMAT_R16G16_SNORM)) { ID3D11ShaderResourceView* v[3] = {g_zero.srv, s[1], s[1]}; c->PSSetShaderResources(0, 3, v); }
            } else if (twins) {
                if (make(c, w, od, rd.Format)) { if (!(w.ok && g_frame - w.frame <= 2)) ++n_first; ID3D11ShaderResourceView* v = w.ok && g_frame - w.frame <= 2 ? w.srv : s[1]; c->PSSetShaderResources(2, 1, &v); }
            }
        }
        if (m) m->Release(); if (cur) cur->Release(); if (prev) prev->Release();
    }
    for (auto* x : s) if (x) x->Release(); return false;
}
bool before_indexed(ID3D11DeviceContext* c, unsigned indices) { return before_draw(c, indices == 3 ? 4 : indices); }   // 3 = "full-screen" only for the plain kind
void after_draw(ID3D11DeviceContext* c) {
    reticle::after(c); hud_after(c); obj_after(c); const auto what = g_after; g_after = kNone; if (what == kNone) return;
    ID3D11RenderTargetView* rt = nullptr; c->OMGetRenderTargets(1, &rt, nullptr); ID3D11Texture2D* out = tex_of(rt); D3D11_RENDER_TARGET_VIEW_DESC rd{}; if (rt) { rt->GetDesc(&rd); rt->Release(); }
    if (out) {
        D3D11_TEXTURE2D_DESC d; out->GetDesc(&d);
        if (what == kTaa) {
            Twin& w = g_taa[g_eye]; if (w.t && !g_quiet && twins) { c->CopyResource(w.t, out); w.ok = true; w.frame = g_frame; }
            c->PSSetShaderResources(0, 1, &g_keep[0]); c->PSSetShaderResources(2, 1, &g_keep[1]);
        } else if (sharedExposure && make(c, g_expo, d, rd.Format)) {      // both eyes the same brightness: the first eye's exposure
            ++n_expo; if (g_eye == 0) { c->CopyResource(g_expo.t, out); g_expo.frame = g_frame; g_expo.ok = true; } else if (g_expo.ok && g_expo.frame == g_frame) c->CopyResource(out, g_expo.t);
        }
        out->Release();
    }
    if (what == kTaa) { drop(g_keep[0]); drop(g_keep[1]); }
}
void line(char* b, size_t n) { snprintf(b, n, "smoothing passes %u (started again %u), exposure passes %u, movement pictures %u, moving things %u", n_taa.load(), n_first.load(), n_expo.load(), n_motion.load(), n_objects); }
}
