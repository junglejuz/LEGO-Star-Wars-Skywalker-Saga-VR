// Offline test of the marker lift: a made-up HUD with health bars, a software graphics device, no game, no headset, nothing on the card.
#include "../src/markers.hpp"
#include <d3d11.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
using namespace mod;
int main() {
    ID3D11Device* d = nullptr; ID3D11DeviceContext* c = nullptr; if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c))) return printf("no device\n"), 1;
    const UINT W = 1520, H = 1632; auto tex = [&](UINT w, UINT h, D3D11_USAGE u, UINT bind, UINT cpu, const void* p) { D3D11_TEXTURE2D_DESC t{w, h, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, u, bind, cpu, 0}; D3D11_SUBRESOURCE_DATA s{p, w * 4, 0}; ID3D11Texture2D* r = nullptr; d->CreateTexture2D(&t, p ? &s : nullptr, &r); return r; };
    // camera at the middle, no turn; three bars: red 3 m, green 9 m right beside it, blue at the page's right edge
    markers::Set s{}; float I[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}; memcpy(s.rows, I, 64); s.tanY = .5f; s.tanX = .5f * 16 / 9; const float band = W * .5625f / H; const float u[3] = {.50f, .60f, .985f}, z[3] = {3, 9, 5}; const uint32_t col[3] = {0xFF0000FF, 0xFF00FF00, 0xFFFF0000};
    std::vector<uint32_t> hud(W * H, 0); s.n = 3; s.ok = true; for (int i = 0; i < 3; ++i) { s.bar[i] = true; s.at[i][0] = (u[i] * 2 - 1) * s.tanX * z[i]; s.at[i][1] = 0; s.at[i][2] = z[i]; const int cx = int(u[i] * W), cy = H / 2; for (int y = cy - 10; y < cy + 10; ++y) for (int x = cx - 60; x < cx + 60; ++x) if (x >= 0 && x < int(W)) hud[y * W + x] = col[i]; }
    const int X = 40; for (int y = 400; y < 440; ++y) for (int x = X; x < X + 40; ++x) hud[y * W + x] = 0xFFFFFFFF;        // a fixed piece (hearts): must stay
    ID3D11Texture2D* h = tex(W, H, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, hud.data()); ID3D11RenderTargetView* hr = nullptr; d->CreateRenderTargetView(h, nullptr, &hr);
    markers::lift(d, c, h, hr, s); auto read = [&](ID3D11Texture2D* t) { ID3D11Texture2D* r = tex(W, H, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, nullptr); c->CopyResource(r, t); D3D11_MAPPED_SUBRESOURCE m; c->Map(r, 0, D3D11_MAP_READ, 0, &m); std::vector<uint32_t> o(W * H); for (UINT y = 0; y < H; ++y) memcpy(&o[y * W], (char*)m.pData + y * m.RowPitch, W * 4); c->Unmap(r, 0); r->Release(); return o; };
    int bad = 0; auto check = [&](const char* n, double v, double lo, double hi) { const bool ok = v >= lo && v <= hi; bad += !ok; printf("%s %-58s %.1f (want %.1f to %.1f)\n", ok ? "ok  " : "FAIL", n, v, lo, hi); };
    auto left = read(h); int n[4]{}; for (auto p : left) for (int i = 0; i < 3; ++i) n[i] += p == col[i]; for (auto p : left) n[3] += p == 0xFFFFFFFF; check("bars left on the flat HUD, points", n[0] + n[1] + n[2], 0, 0); check("fixed piece still on the flat HUD, points", n[3], 1600, 1600);
    double at[2][3], num[2][3]; for (int e = 0; e < 2; ++e) {
        ID3D11Texture2D* t = tex(W, H, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, nullptr); ID3D11RenderTargetView* r = nullptr; d->CreateRenderTargetView(t, nullptr, &r); const float zero[4]{0, 0, 0, 1}; c->ClearRenderTargetView(r, zero);
        EyeCam cam{}; memcpy(cam.view, I, 64); cam.view[12] = e ? -.032f : .032f; float P[16] = {.8f,0,0,0, 0,.75f,0,0, 0,0,1,1, 0,0,-.1f,0}; memcpy(cam.projPlain, P, 64); memcpy(cam.proj, P, 64);
        markers::draw(c, r, W, H, cam, s, 1.35f); auto o = read(t); for (int i = 0; i < 3; ++i) { double sum = 0; int k = 0; for (UINT y = 0; y < H; ++y) for (UINT x = 0; x < W; ++x) if (o[y * W + x] == col[i]) { sum += x; ++k; } at[e][i] = k ? sum / k : -1; num[e][i] = k; } r->Release(); t->Release(); }
    for (int i = 0; i < 3; ++i) { char t[80]; const double want = .064 / z[i] * .8 * W / 2; snprintf(t, sizeof t, "bar %d at %.0f m: shift between the eyes, pixels", i, z[i]); check(t, at[0][i] - at[1][i], want - 1, want + 1); }
    const double full = num[0][0]; check("near bar drawn, points", full, 500, 9000); check("far bar drawn once: its size against the near one, %", 100 * num[0][1] / full, 85, 115); // 69 % of it is on the page; 41 degrees to the side a flat picture stretches things by 1 / cos^3 = 2.3
    check("bar at the edge: size against a whole one, %", 100 * num[0][2] / full, 140, 180);
    printf(bad ? "%d FAILED\n" : "all fine\n", bad); return bad;
}
