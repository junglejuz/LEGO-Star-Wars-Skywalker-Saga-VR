// Offline test of src/dlss.cpp: no game, no headset. dlss_offline.exe [preset] [mode]  mode bits: 1 = big movement patch, 2 = no nudge handling, 4 = old state swap
#include "../src/dlss.hpp"
#include <d3d11.h>
#include <dxgi.h>
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <vector>
#include <cmath>
#include <windows.h>
#include "core/util/log.h"
using namespace mod;
int main(int n, char** a) {
    dlss::preset = n > 1 ? atoi(a[1]) : 0; const int mode = n > 2 ? atoi(a[2]) : 0; dlss::net = false; dlss::plain = !(mode & 2); dlss::swapState = (mode & 4) != 0;
    ID3D11Device* d = nullptr; ID3D11DeviceContext* c = nullptr; D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0, got;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, mode & 8 ? &fl : nullptr, mode & 8 ? 1 : 0, D3D11_SDK_VERSION, &d, &got, &c))) return 1;
    for (int i = 0; i < 400 && !dlss::ready(d); ++i) Sleep(25); printf("level %X, %s\n", got, dlss::line()); if (n > 1 && !strcmp(a[1], "start")) { fflush(stdout); TerminateProcess(GetCurrentProcess(), 0); }
    const UINT w = 1304, h = 1392, ow = 2064, oh = 2208; std::vector<uint32_t> col(w * h); std::vector<float> dep(w * h * 2); std::vector<int16_t> mot(w * h * 2);
    for (UINT y = 0; y < h; ++y) for (UINT x = 0; x < w; ++x) { col[y * w + x] = 0xFF000000 | (((x / 16 + y / 16) & 1) ? 0xB0A090 : 0x405060); dep[(y * w + x) * 2] = .9f + .0001f * (y % 100); if ((mode & 1) && x > 500 && x < 800 && y > 500 && y < 900) { mot[(y * w + x) * 2] = -29000; mot[(y * w + x) * 2 + 1] = 8000; } }
    if (n > 3) {   // replay pictures saved in the game by `mvsave`: tmp/<tag>_colour0_..., depth0, move0
        auto rd = [&](const char* what, void* to, size_t bytes) { char f[300]; snprintf(f, sizeof f, "tmp/%s_%s0_%ux%u.bin", a[3], what, w, h); FILE* i = fopen(f, "rb"); const size_t k = i ? fread(to, 1, bytes, i) : 0; if (i) fclose(i); printf("%s %zu of %zu\n", f, k, bytes); };
        rd("colour", col.data(), w * h * 4); std::vector<float> z(w * h); rd("depth", z.data(), w * h * 4); for (size_t i = 0; i < z.size(); ++i) dep[i * 2] = z[i];
        std::vector<uint16_t> m(w * h * 2); rd("move", m.data(), w * h * 4); auto f = [](uint16_t x) { const int k = x >> 10 & 31; const float s = x & 0x8000 ? -1.f : 1.f; return k ? s * std::ldexp(float((x & 1023) | 1024), k - 25) : s * std::ldexp(float(x & 1023), -24); };
        for (size_t i = 0; i < m.size(); ++i) { const float v = f(m[i]); mot[i] = int16_t(std::lround((v < -1 ? -1 : v > 1 ? 1 : v) * 32767)); }
    }
    auto mk = [&](DXGI_FORMAT f, const void* p, UINT pitch, UINT bind) { D3D11_TEXTURE2D_DESC t{w, h, 1, 1, f, {1, 0}, D3D11_USAGE_DEFAULT, bind, 0, 0}; D3D11_SUBRESOURCE_DATA s{p, pitch, 0}; ID3D11Texture2D* r = nullptr; const HRESULT hr = d->CreateTexture2D(&t, p ? &s : nullptr, &r); if (FAILED(hr)) printf("texture %d %08lX\n", int(f), hr); return r; };
    ID3D11Texture2D *C = mk(DXGI_FORMAT_R8G8B8A8_UNORM, col.data(), w * 4, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET), *Z = mk(DXGI_FORMAT_R32G8X24_TYPELESS, dep.data(), w * 8, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DEPTH_STENCIL), *M = mk(DXGI_FORMAT_R16G16_SNORM, mot.data(), w * 4, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
    auto halton = [](int i, int b) { float f = 1, r = 0; while (i) { f /= b; r += f * (i % b); i /= b; } return r - .5f; };
    if (mode & 32) {   // dlss_offline 0 32: the repair, at game pace (6 s): the right eye counts as dead once, must be rebuilt, and both must be shown again
        dlss::net = true; int shown = 0, hidden = 0; bool last = false; for (int k = 1; k <= 540; ++k) { if (k == 180) dlss::blank = 2; for (int e = 0; e < 2; ++e) { dlss::In in{}; in.colour = C; in.depth = Z; in.motion = M; in.w = w; in.h = h; in.outW = ow; in.outH = oh; in.frame = k; in.cam.jx = halton(k % 16 + 1, 2); in.cam.jy = halton(k % 16 + 1, 3); last = dlss::run(c, e, in) != nullptr; ++(last ? shown : hidden); } c->Flush(); Sleep(11); if (d->GetDeviceRemovedReason() != S_OK) { printf("DEVICE LOST\n"); return 3; } }
        printf("repair test: shown %d, hidden %d, at the end %s, test mark %d; %s\n", shown, hidden, last ? "shown" : "HIDDEN", dlss::blank, dlss::line()); fflush(stdout); TerminateProcess(GetCurrentProcess(), last && hidden && !dlss::blank ? 0 : 4);
    }
    if (mode & 16) {   // swap models and sizes under load, card kept busy: dlss_offline 0 16. Passes when the device survives and the last pictures are lit
        const int models[] = {0, 11, 5, 6, 10, 0, 13, 5}; int bad = 0, k = 0; const ULONGLONG t0 = GetTickCount64();
        for (; GetTickCount64() - t0 < 40000; ++k) {
            dlss::preset = models[k / 7 % 8]; const bool less = k / 50 & 1;
            for (int e = 0; e < 2; ++e) { dlss::In in{}; in.colour = C; in.depth = Z; in.motion = M; in.w = w; in.h = h; in.outW = less ? 1800 : ow; in.outH = less ? 1920 : oh; in.frame = k + 1; in.cam.jx = halton(k % 16 + 1, 2); in.cam.jy = halton(k % 16 + 1, 3); if (!dlss::run(c, e, in)) ++bad; }
            c->Flush(); if (const HRESULT r = d->GetDeviceRemovedReason(); r != S_OK) { printf("DEVICE LOST %08lX at frame %d\n", r, k); return 3; }
        }
        printf("swap test: %d frames, %d without a picture, device fine; %s\n", k, bad, dlss::line()); fflush(stdout); TerminateProcess(GetCurrentProcess(), bad ? 4 : 0);
    }
    for (int k = 1; k <= 60; ++k) for (int e = 0; e < 2; ++e) {
        dlss::In in{}; in.colour = C; in.depth = Z; in.motion = M; in.w = w; in.h = h; in.outW = ow; in.outH = oh; in.frame = k; in.cam.jx = halton(k % 16 + 1, 2); in.cam.jy = halton(k % 16 + 1, 3);
        ID3D11ShaderResourceView* v = dlss::run(c, e, in); if (!v) { printf("frame %d eye %d: nothing (%s)\n", k, e, dlss::line()); return 2; }
        if (k == 1 || k == 5 || k == 60) { ID3D11Resource* r; v->GetResource(&r); D3D11_TEXTURE2D_DESC t{ow, oh, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0}; ID3D11Texture2D* s; d->CreateTexture2D(&t, nullptr, &s); c->CopyResource(s, r); D3D11_MAPPED_SUBRESOURCE m; c->Map(s, 0, D3D11_MAP_READ, 0, &m);
            double sum = 0; for (UINT y = 0; y < oh; y += 8) for (UINT x = 0; x < ow * 4; ++x) if (x % 4 != 3) sum += static_cast<uint8_t*>(m.pData)[y * m.RowPitch + x]; c->Unmap(s, 0); s->Release(); r->Release(); printf("preset %d mode %d frame %d eye %d mean %.1f\n", dlss::preset, mode, k, e, sum / (oh / 8) / ow / 3); }
        c->Flush();
    }
    return 0;
}
