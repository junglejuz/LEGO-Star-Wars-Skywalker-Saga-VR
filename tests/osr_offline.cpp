// Offline test of src/osr.cpp: a made-up room, a turning / walking camera, the true other-eye picture is known. osr_offline.exe [turn deg per picture] [walk m] [object %] [bits: 1 nudge inside the movement as the game has it, 2 places held inside the picture, 4 a moving box] [tag]
#include "../src/osr.hpp"
#include <d3d11.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <execution>
#include <numeric>
#include <vector>
#include <windows.h>
using namespace mod;
struct V { double x, y, z; }; static V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; } static V operator*(V a, double s) { return {a.x * s, a.y * s, a.z * s}; } static double dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
struct Cam { V p, r, u, f; double sx, sy, ox, oy; };
static Cam cam(double yaw, V at, int eye) {
    const double L = eye ? .84 : 1.376, R = eye ? 1.376 : .84, U = 1.1, D = 1.25; Cam c; c.r = {std::cos(yaw), 0, -std::sin(yaw)}; c.u = {0, 1, 0}; c.f = {std::sin(yaw), 0, std::cos(yaw)}; static const double apart = getenv("APART") ? atof(getenv("APART")) : 1; c.p = at + c.r * ((eye ? .032 : -.032) * apart);
    c.sx = 2 / (L + R); c.sy = 2 / (U + D); c.ox = -(R - L) / (R + L); c.oy = -(U - D) / (U + D); return c;
}
static const double NZ = getenv("NEARZ") ? atof(getenv("NEARZ")) : .1, PA = 1000 / (1000 - NZ), PB = NZ * 1000 / (1000 - NZ);
static double boxX = 0;                       // the moving thing
struct Hit { double t; int face; V at; };
static Hit trace(V o, V d) {
    Hit h{1e9, 0, {}}; const double lo[3] = {-2.2, -1.5, -9}, hi[3] = {2.2, 1.9, 9}; const double O[3] = {o.x, o.y, o.z}, Dd[3] = {d.x, d.y, d.z};
    for (int a = 0; a < 3; ++a) if (std::abs(Dd[a]) > 1e-9) { const double t = ((Dd[a] > 0 ? hi[a] : lo[a]) - O[a]) / Dd[a]; if (t > 1e-6 && t < h.t) h = {t, a * 2 + (Dd[a] > 0), {}}; }
    const double bl[3] = {boxX - .3, -1.5, 1.6}, bh[3] = {boxX + .3, -.2, 2.2}; double t0 = 0, t1 = 1e9; int ax = 0; for (int a = 0; a < 3; ++a) { double p = (bl[a] - O[a]) / Dd[a], q = (bh[a] - O[a]) / Dd[a]; if (p > q) std::swap(p, q); if (p > t0) { t0 = p; ax = a; } t1 = std::min(t1, q); }
    if (t0 < t1 && t0 < h.t) h = {t0, 6 + ax, {}}; h.at = o + d * h.t; return h;
}
static V paint(const Hit& h) {
    double a, b; V p = h.at; if (h.face >= 6) p.x -= boxX; const int k = h.face >= 6 ? h.face - 6 : h.face / 2; if (k == 0) { a = p.z; b = p.y; } else if (k == 1) { a = p.x; b = p.z; } else { a = p.x; b = p.y; }
    const bool seam = std::abs(a / .8 - std::round(a / .8)) < .012 || std::abs(b / .6 - std::round(b / .6)) < .012; const double u = a / .4 - std::floor(a / .4), v = b / .3 - std::floor(b / .3); const int cell = int(std::floor(a / .4)) * 7 + int(std::floor(b / .3)) * 3;
    if (h.face >= 6) return u < .5 ? V{230, 190, 60} : V{90, 60, 40}; if (seam) return {60, 62, 66}; if ((cell & 3) == 0 && u > .2 && u < .8 && v > .25 && v < .75) return {235, 20, 20}; const double g = 170 + 25 * std::sin(a * 9) * std::cos(b * 7); return {g, g, g + 4};
}
static void fill(const Cam& c, float* view, float* P) {
    const V x[3] = {c.r, c.u, c.f}; for (int j = 0; j < 3; ++j) { view[j] = float(x[j].x); view[4 + j] = float(x[j].y); view[8 + j] = float(x[j].z); view[12 + j] = float(-dot(c.p, x[j])); } view[3] = view[7] = view[11] = 0; view[15] = 1;
    memset(P, 0, 64); P[0] = float(c.sx); P[5] = float(c.sy); P[8] = float(c.ox); P[9] = float(c.oy); P[10] = float(PA); P[14] = float(-PB); P[11] = 1;
}
static void picture(const Cam& c, int w, int h, std::vector<uint32_t>& out, int ss) {
    out.resize(size_t(w) * h); std::vector<int> rows(h); std::iota(rows.begin(), rows.end(), 0);
    std::for_each(std::execution::par, rows.begin(), rows.end(), [&](int y) { for (int x = 0; x < w; ++x) { V s{}; for (int i = 0; i < ss * ss; ++i) { const double nx = (x + (i % ss + .5) / ss) / w * 2 - 1, ny = 1 - (y + (i / ss + .5) / ss) / h * 2; const V d = c.r * ((nx - c.ox) / c.sx) + c.u * ((ny - c.oy) / c.sy) + c.f; s = s + paint(trace(c.p, d)); }
        s = s * (1. / (ss * ss)); out[size_t(y) * w + x] = 0xFF000000 | uint32_t(s.z) << 16 | uint32_t(s.y) << 8 | uint32_t(s.x); } });
}
static void bmp(const char* f, const std::vector<uint32_t>& p, int w, int h) { BITMAPFILEHEADER a{}; BITMAPINFOHEADER b{}; a.bfType = 0x4D42; a.bfOffBits = sizeof a + sizeof b; a.bfSize = a.bfOffBits + w * h * 4; b.biSize = sizeof b; b.biWidth = w; b.biHeight = -h; b.biPlanes = 1; b.biBitCount = 32; std::vector<uint32_t> q(p); for (auto& v : q) v = (v & 0xFF00FF00) | (v & 255) << 16 | (v >> 16 & 255); if (FILE* o = fopen(f, "wb")) { fwrite(&a, sizeof a, 1, o); fwrite(&b, sizeof b, 1, o); fwrite(q.data(), 4, q.size(), o); fclose(o); } }
int main(int n, char** a) {
    const double turn = (n > 1 ? atof(a[1]) : 0) * 3.14159265 / 180, walk = n > 2 ? atof(a[2]) : 0; osr::objectMotion = n > 3 ? atoi(a[3]) : 100; const int bits = n > 4 ? atoi(a[4]) : 0; const char* tag = n > 5 ? a[5] : "t";
    setvbuf(stdout, nullptr, _IONBF, 0);
    ID3D11Device* d = nullptr; ID3D11DeviceContext* c = nullptr; D3D_FEATURE_LEVEL got; if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &got, &c))) return 1;
    for (int i = 0; i < 400 && !osr::ready(d); ++i) Sleep(25); if (!osr::ready(d)) { printf("%s\n", osr::line()); return 1; }
    const int w = 1304, h = 1392, W = 2064, H = 2208; auto halton = [](int i, int b) { double f = 1, r = 0; while (i) { f /= b; r += f * (i % b); i /= b; } return r - .5; };
    Cam was[2]{}; double boxWas[2]{}; double jw[2][2]{}; std::vector<uint32_t> col, truth, made; std::vector<float> dep(size_t(w) * h * 2); std::vector<int16_t> mot(size_t(w) * h * 2);
    auto mk = [&](DXGI_FORMAT f, int tw, int th, const void* p, UINT pitch, UINT bind) { D3D11_TEXTURE2D_DESC t{UINT(tw), UINT(th), 1, 1, f, {1, 0}, D3D11_USAGE_DEFAULT, bind, 0, 0}; D3D11_SUBRESOURCE_DATA s{p, pitch, 0}; ID3D11Texture2D* r = nullptr; d->CreateTexture2D(&t, &s, &r); return r; };
    const int last = 13;
    for (int k = 0; k <= last; ++k) {
        printf(".%d", k); const int e = k & 1; const V at{.3 + k * walk * .6, 0, -2 + k * walk}; static const double Y0 = getenv("YAW") ? atof(getenv("YAW")) : .5; const double yaw = Y0 + k * turn; if (bits & 4) boxX = -.4 + k * .02; const Cam now = cam(yaw, at, e), other = cam(yaw, at, e ^ 1); if (k < 2) { was[e] = now; boxWas[e] = boxX; }
        const double jx = halton((k >> 1) % 32 + 1, 2), jy = halton((k >> 1) % 32 + 1, 3);
        picture(now, W, H, col, 1); std::vector<int> rows(h); std::iota(rows.begin(), rows.end(), 0); const Cam pr = was[e]; const double db = boxX - boxWas[e];
        std::for_each(std::execution::par, rows.begin(), rows.end(), [&](int y) { for (int x = 0; x < w; ++x) { const double nx = (x + .5) / w * 2 - 1, ny = 1 - (y + .5) / h * 2; const V dir = now.r * ((nx - now.ox) / now.sx) + now.u * ((ny - now.oy) / now.sy) + now.f; Hit q = trace(now.p, dir);
            dep[(size_t(y) * w + x) * 2] = float(PA - PB / q.t); V p = q.at; if (q.face >= 6) p.x -= db; const V v = p + pr.p * -1.; const double z = dot(v, pr.f), px = dot(v, pr.r) / z * pr.sx + pr.ox, py = dot(v, pr.u) / z * pr.sy + pr.oy;
            double ux = (px + 1) / 2, uy = (1 - py) / 2; if (bits & 2) { ux = std::clamp(ux, .5 / w, 1 - .5 / w); uy = std::clamp(uy, .5 / h, 1 - .5 / h); } double mx = ux - (x + .5) / w, my = uy - (y + .5) / h; if (bits & 1) { mx -= jx / w; my -= jy / h; }
            mot[(size_t(y) * w + x) * 2] = int16_t(std::lround(std::clamp(mx, -1., 1.) * 32767)); mot[(size_t(y) * w + x) * 2 + 1] = int16_t(std::lround(std::clamp(my, -1., 1.) * 32767)); } });
        ID3D11Texture2D *C = mk(DXGI_FORMAT_R8G8B8A8_UNORM, W, H, col.data(), W * 4, D3D11_BIND_SHADER_RESOURCE), *Z = mk(DXGI_FORMAT_R32G8X24_TYPELESS, w, h, dep.data(), w * 8, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DEPTH_STENCIL), *M = mk(DXGI_FORMAT_R16G16_SNORM, w, h, mot.data(), w * 4, D3D11_BIND_SHADER_RESOURCE);
        EyeCam ec[2]{}; static const double AWAY = getenv("OFFSET") ? atof(getenv("OFFSET")) : 0; for (int i = 0; i < 2; ++i) { Cam cc = i == e ? now : other; cc.p.x -= AWAY; cc.p.z += AWAY * .3; fill(cc, ec[i].view, ec[i].projPlain); memcpy(ec[i].proj, ec[i].projPlain, 64); ec[i].jx = float(jx); ec[i].jy = float(jy); ec[i].nearZ = float(NZ); ec[i].farZ = 1000; }
        ID3D11ShaderResourceView* v = osr::run(c, e, C, Z, M, ec, 11.1f); c->Flush(); Sleep(30);
        if (v && k >= last - 1) {
            ID3D11Resource* r; v->GetResource(&r); D3D11_TEXTURE2D_DESC t{UINT(W), UINT(H), 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0}; ID3D11Texture2D* s; d->CreateTexture2D(&t, nullptr, &s); c->CopyResource(s, r); D3D11_MAPPED_SUBRESOURCE m; c->Map(s, 0, D3D11_MAP_READ, 0, &m); made.resize(size_t(W) * H); for (int y = 0; y < H; ++y) memcpy(&made[size_t(y) * W], static_cast<char*>(m.pData) + y * m.RowPitch, W * 4); c->Unmap(s, 0); s->Release(); r->Release();
            picture(other, W, H, truth, 1); size_t bad = 0, area = 0, badMid = 0, mid = 0; for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) { int g = 255; for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) { const int X = std::clamp(x + dx, 0, W - 1), Y = std::clamp(y + dy, 0, H - 1); const uint32_t p = made[size_t(y) * W + x], q = truth[size_t(Y) * W + X]; int z = 0; for (int i = 0; i < 24; i += 8) z = std::max(z, std::abs(int(p >> i & 255) - int(q >> i & 255))); g = std::min(g, z); } ++area; bad += g > 40; if (x > W / 5 && x < W * 4 / 5) { ++mid; badMid += g > 40; } }
            printf("turn %s walk %s object %d bits %d picture %d: eye %d made from eye %d, wrong %.2f %% (middle %.2f %%)\n", n > 1 ? a[1] : "0", n > 2 ? a[2] : "0", osr::objectMotion, bits, k, e ^ 1, e, 100. * bad / area, 100. * badMid / mid);
            char f[200]; snprintf(f, sizeof f, "tmp/osr_%s_%d.bmp", tag, e ^ 1); bmp(f, made, W, H); snprintf(f, sizeof f, "tmp/osr_%s_%d_true.bmp", tag, e ^ 1); bmp(f, truth, W, H);
        } else if (k >= last - 1) printf("nothing: %s\n", osr::line());
        C->Release(); Z->Release(); M->Release(); was[e] = now; boxWas[e] = boxX;
    }
    fflush(stdout); TerminateProcess(GetCurrentProcess(), 0); return 0;   // the library spins at a normal exit
}
