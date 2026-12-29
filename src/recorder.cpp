#include "recorder.hpp"
#include "core/util/log.h"
#include <cstdio>
#include <thread>
#include <vector>
namespace mod::recorder {
int want = 0;
namespace {
struct Shot { Head h; ID3D11Texture2D* t[3]{}; }; std::vector<Shot> g_shots; int g_left = 0; bool g_writing = false;
}
void take(ID3D11DeviceContext* ctx, int eye, ID3D11Resource* finished, ID3D11Texture2D* depth, ID3D11Texture2D* motion, const EyeCam cam[2], uint32_t frame) {
    if (want > 0 && !g_writing) { g_left = want * 2; want = 0; g_shots.reserve(size_t(g_left)); }
    if (!finished || !depth || !motion) return;
    if (g_left > 0) {
        --g_left; ID3D11Device* dev = nullptr; ctx->GetDevice(&dev); ID3D11Texture2D* pic = nullptr; finished->QueryInterface(&pic); if (!pic) { dev->Release(); return; }
        Shot s; ID3D11Texture2D* from[3] = {pic, depth, motion}; D3D11_TEXTURE2D_DESC d[3]; bool ok = true;
        for (int i = 0; i < 3; ++i) { from[i]->GetDesc(&d[i]); D3D11_TEXTURE2D_DESC q = d[i]; q.Usage = D3D11_USAGE_STAGING; q.BindFlags = q.MiscFlags = 0; q.CPUAccessFlags = D3D11_CPU_ACCESS_READ; ok = ok && SUCCEEDED(dev->CreateTexture2D(&q, nullptr, &s.t[i])); if (ok) ctx->CopyResource(s.t[i], from[i]); }
        s.h = {{'R', 'E', 'C', '1'}, frame, uint32_t(eye), d[0].Width, d[0].Height, d[1].Width, d[1].Height, 0, {cam[0], cam[1]}}; pic->Release(); dev->Release();
        if (ok) g_shots.push_back(s); else { for (auto* x : s.t) if (x) x->Release(); BVR_LOG("[record] no memory after %zu pictures", g_shots.size()); g_left = 0; }
        if (g_left > 0) return;
    }
    if (g_shots.empty() || g_writing) return;
    g_writing = true; wchar_t dir[300]; swprintf_s(dir, L"%s\\rec", bvr::log::data_dir()); CreateDirectoryW(dir, nullptr); int n = 0;
    for (auto& s : g_shots) {                                                   // a few seconds without a new picture: test only
        wchar_t f[340]; swprintf_s(f, L"%s\\%03d_%u.bin", dir, n / 2, s.h.eye); ++n; FILE* w = _wfopen(f, L"wb"); if (w) fwrite(&s.h, sizeof s.h, 1, w);
        for (int i = 0; i < 3; ++i) { D3D11_TEXTURE2D_DESC d; s.t[i]->GetDesc(&d); D3D11_MAPPED_SUBRESOURCE m; if (w && SUCCEEDED(ctx->Map(s.t[i], 0, D3D11_MAP_READ, 0, &m))) {
            std::vector<uint32_t> row(d.Width); const bool wide = d.Format == DXGI_FORMAT_R32G8X24_TYPELESS;
            for (UINT y = 0; y < d.Height; ++y) { const uint32_t* p = reinterpret_cast<const uint32_t*>(static_cast<const char*>(m.pData) + size_t(y) * m.RowPitch); if (wide) for (UINT x = 0; x < d.Width; ++x) row[x] = p[x * 2]; fwrite(wide ? row.data() : p, 4, d.Width, w); }
            ctx->Unmap(s.t[i], 0); } s.t[i]->Release(); }
        if (w) fclose(w);
    }
    BVR_LOG("[record] %d pictures written", n); g_shots.clear(); g_writing = false;
}
}
