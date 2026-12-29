// Replays pictures recorded in the game (`record N`, src/recorder.cpp). Each step one eye goes in, as in the game; the made eye is compared with the really drawn one.
// replay_offline.exe <folder> <osr|rebuild|join> [tag] [object %] [first eye] [extra rebuild commands ...]   writes tmp/<tag>_<n>_<eye>.bmp (made) and _true.bmp for the last two
#include "../src/osr.hpp"
#include "../src/recorder.hpp"
#include "core/rebuild/recon.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <windows.h>
using namespace mod;
struct Rec { recorder::Head h; std::vector<uint32_t> col, mot; std::vector<uint32_t> dep; };
static bool load(const char* dir, int n, int e, Rec& r) {
    char f[400]; snprintf(f, sizeof f, "%s\\%03d_%d.bin", dir, n, e); FILE* w = fopen(f, "rb"); if (!w) return false; bool ok = fread(&r.h, sizeof r.h, 1, w) == 1; r.col.resize(size_t(r.h.w) * r.h.h); r.dep.resize(size_t(r.h.dw) * r.h.dh); r.mot.resize(r.dep.size());
    ok = ok && fread(r.col.data(), 4, r.col.size(), w) == r.col.size() && fread(r.dep.data(), 4, r.dep.size(), w) == r.dep.size() && fread(r.mot.data(), 4, r.mot.size(), w) == r.mot.size(); fclose(w); return ok;
}
static void bmp(const char* f, const std::vector<uint32_t>& p, int w, int h) { BITMAPFILEHEADER a{}; BITMAPINFOHEADER b{}; a.bfType = 0x4D42; a.bfOffBits = sizeof a + sizeof b; a.bfSize = a.bfOffBits + w * h * 4; b.biSize = sizeof b; b.biWidth = w; b.biHeight = -h; b.biPlanes = 1; b.biBitCount = 32;
    std::vector<uint32_t> q(p); for (auto& x : q) x = 0xFF000000 | (x & 0xFF00) | (x & 0xFF) << 16 | (x >> 16 & 0xFF); FILE* o = fopen(f, "wb"); fwrite(&a, sizeof a, 1, o); fwrite(&b, sizeof b, 1, o); fwrite(q.data(), 4, q.size(), o); fclose(o); }
int main(int n, char** a) {
    if (n < 3) return 1; const char *dir = a[1], *tag = n > 3 ? a[3] : "replay"; const std::string how = a[2]; osr::objectMotion = n > 4 ? atoi(a[4]) : 100; const int first = n > 5 ? atoi(a[5]) : 0; setvbuf(stdout, nullptr, _IONBF, 0);
    ID3D11Device* d = nullptr; ID3D11DeviceContext* c = nullptr; D3D_FEATURE_LEVEL got; if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &got, &c))) return 1;
    if (how != "rebuild") { for (int i = 0; i < 400 && !osr::ready(d); ++i) Sleep(25); if (!osr::ready(d)) { printf("%s\n", osr::line()); return 1; } }
    vrc_recon_set(1); vrc_recon_cmd("recon preset 2"); vrc_recon_cmd("recon post 1"); for (int i = 6; i < n; ++i) vrc_recon_cmd(a[i]);
    auto mk = [&](DXGI_FORMAT f, int w, int h, const void* p, UINT pitch, UINT bind) { D3D11_TEXTURE2D_DESC t{UINT(w), UINT(h), 1, 1, f, {1, 0}, D3D11_USAGE_DEFAULT, bind, 0, 0}; D3D11_SUBRESOURCE_DATA s{p, pitch, 0}; ID3D11Texture2D* r = nullptr; d->CreateTexture2D(&t, &s, &r); return r; };
    auto view = [&](ID3D11Texture2D* t) { D3D11_SHADER_RESOURCE_VIEW_DESC s{}; s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; s.Texture2D.MipLevels = 1; s.Format = DXGI_FORMAT_R8G8B8A8_UNORM; ID3D11ShaderResourceView* v = nullptr; d->CreateShaderResourceView(t, &s, &v); return v; };
    int total = 0; { Rec r; while (load(dir, total, 0, r)) ++total; } double sum = 0, sumMid = 0; int cnt = 0;
    for (int k = 0; k < total; ++k) {
        const int e = (k + first) & 1; Rec in, truth; if (!load(dir, k, e, in) || !load(dir, k, e ^ 1, truth)) break; const int W = int(in.h.w), H = int(in.h.h), w = int(in.h.dw), h = int(in.h.dh);
        std::vector<uint32_t> z2(in.dep.size() * 2); for (size_t i = 0; i < in.dep.size(); ++i) z2[i * 2] = in.dep[i];
        ID3D11Texture2D *C = mk(DXGI_FORMAT_R8G8B8A8_UNORM, W, H, in.col.data(), W * 4, D3D11_BIND_SHADER_RESOURCE), *Z = mk(DXGI_FORMAT_R32G8X24_TYPELESS, w, h, z2.data(), w * 8, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DEPTH_STENCIL), *M = mk(DXGI_FORMAT_R16G16_TYPELESS, w, h, in.mot.data(), w * 4, D3D11_BIND_SHADER_RESOURCE);
        const EyeCam &D = in.h.cam[e], &O = in.h.cam[e ^ 1]; ID3D11ShaderResourceView *v = nullptr, *mine = nullptr; ID3D11Texture2D* out = nullptr;
        if (how != "rebuild") v = osr::run(c, e, C, Z, M, in.h.cam, 11.1f);
        if (how != "osr") { vrc_recon_set_render_size(e, UINT(w), UINT(h)); if (vrc_recon_build_post(c, e, C, Z, D.view, D.proj, D.projPlain, O.view, O.projPlain, &out) && out) { v = view(out); } }
        c->Flush(); Sleep(20);
        if (v) {
            ID3D11Resource* r; v->GetResource(&r); D3D11_TEXTURE2D_DESC t{UINT(W), UINT(H), 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0}; ID3D11Texture2D* s; d->CreateTexture2D(&t, nullptr, &s); c->CopyResource(s, r); r->Release(); D3D11_MAPPED_SUBRESOURCE m; c->Map(s, 0, D3D11_MAP_READ, 0, &m); std::vector<uint32_t> made(size_t(W) * H); for (int y = 0; y < H; ++y) memcpy(&made[size_t(y) * W], static_cast<char*>(m.pData) + size_t(y) * m.RowPitch, W * 4); c->Unmap(s, 0); s->Release();
            size_t bad = 0, area = 0, badMid = 0, mid = 0; for (int y = 2; y < H - 2; y += 2) for (int x = 2; x < W - 2; x += 2) { int g = 255; const uint32_t q = made[size_t(y) * W + x]; for (int dy = -2; dy <= 2; ++dy) for (int dx = -2; dx <= 2; ++dx) { const uint32_t p = truth.col[size_t(y + dy) * W + x + dx]; g = std::min(g, std::max({std::abs(int(p & 255) - int(q & 255)), std::abs(int(p >> 8 & 255) - int(q >> 8 & 255)), std::abs(int(p >> 16 & 255) - int(q >> 16 & 255))})); }
                const bool b = g > 24, in2 = x > W / 5 && x < W * 4 / 5; ++area; bad += b; if (in2) { ++mid; badMid += b; } }
            const double p = 100. * bad / area, q = 100. * badMid / mid; if (k > 3) { sum += p; sumMid += q; ++cnt; } printf("%2d: eye %d made, wrong %.2f %% (middle %.2f %%)\n", k, e ^ 1, p, q);
            if (k >= total - 2) { char f[200]; snprintf(f, sizeof f, "tmp/%s_%d_%d.bmp", tag, k, e ^ 1); bmp(f, made, W, H); snprintf(f, sizeof f, "tmp/%s_%d_%d_true.bmp", tag, k, e ^ 1); bmp(f, truth.col, W, H); }
        } else printf("%2d: nothing (%s)\n", k, how == "rebuild" ? vrc_recon_diag() : osr::line());
        if (mine) mine->Release(); C->Release(); Z->Release(); M->Release();
    }
    if (cnt) printf("%s %s: mean wrong %.2f %% (middle %.2f %%) over %d\n", tag, how.c_str(), sum / cnt, sumMid / cnt, cnt); fflush(stdout); TerminateProcess(GetCurrentProcess(), 0); return 0;
}
