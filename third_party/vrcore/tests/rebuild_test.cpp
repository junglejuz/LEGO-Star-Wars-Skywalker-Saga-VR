// vrcore Stereo Rebuild ground-truth test. A ray-traced scene with exact colour + depth for every eye: the LEFT eye
// is "drawn" this tick, the RIGHT eye's previous tick is its own last real frame, and the RIGHT eye's true picture
// now is the answer. Each slot setting is scored against that answer; pictures go to <exe dir>\rebuild_out\.
//
//   vrcore_rebuild_test [w h] [--warp]       default 1142 x 1224 (half the Quest 3 eye), hardware GPU
//
// Scores (rebuilt vs true right eye, 0-255 colour):
//   PSNR      whole picture, dB (higher = better)
//   bad%      pixels off by more than 24
//   edge      mean error within 3 px of a depth edge of the truth (halos, fringes)
//   fillerr   mean error of the invented (filled) pixels
//   from      share of pixels from the drawn eye / own last frame / fill / nothing
//   gpu ms    the rebuild's own GPU time
#include "core/rebuild/rebuild.h"
#include "core/rebuild/recon.h"
#include "core/rebuild/recon12.h"
#include <d3d12.h>
#include <wrl/client.h>
#include <cstdarg>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <windows.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using bvr::rebuild::EyeView;

namespace {

const char kScene[] = R"HLSL(
#pragma pack_matrix(row_major)
cbuffer S : register(b0) { float4x4 EyeToWorld; float4 Tan; float4 Sz; float4 P; };   // P.x near (reversed-infinite depth)
RWTexture2D<unorm float4> Col : register(u0);
RWTexture2D<float> Dep : register(u1);

void Box(float3 ro, float3 rd, float3 c, float3 h, int id, inout float tb, inout float3 nb, inout int ib) {
    float3 t1 = (c - h - ro) / rd, t2 = (c + h - ro) / rd, a = min(t1, t2), b = max(t1, t2);
    float tn = max(max(a.x, a.y), a.z), tf = min(min(b.x, b.y), b.z);
    if (tn < tf && tn > 0 && tn < tb) { tb = tn; ib = id; nb = (tn == a.x) ? float3(-sign(rd.x), 0, 0) : (tn == a.y) ? float3(0, -sign(rd.y), 0) : float3(0, 0, -sign(rd.z)); }
}
void Ball(float3 ro, float3 rd, float3 c, float r, int id, inout float tb, inout float3 nb, inout int ib) {
    float3 o = ro - c; float A = dot(rd, rd), B = 2 * dot(o, rd), C = dot(o, o) - r * r, D = B * B - 4 * A * C;
    if (D < 0) return; float t = (-B - sqrt(D)) / (2 * A);
    if (t > 0 && t < tb) { tb = t; ib = id; nb = normalize(o + rd * t); }
}
void Pole(float3 ro, float3 rd, float2 c, float r, float y0, float y1, int id, inout float tb, inout float3 nb, inout int ib) {
    float2 o = ro.xz - c, d = rd.xz; float A = dot(d, d), B = 2 * dot(o, d), C = dot(o, o) - r * r, D = B * B - 4 * A * C;
    if (D < 0 || A < 1e-12) return; float t = (-B - sqrt(D)) / (2 * A); float y = ro.y + rd.y * t;
    if (t > 0 && t < tb && y > y0 && y < y1) { tb = t; ib = id; nb = normalize(float3(o.x + d.x * t, 0, o.y + d.y * t)); }
}
float Grid(float2 p, float s) { float2 g = abs(frac(p * s) - 0.5); return min(g.x, g.y) < 0.04 ? 0.35 : 1.0; }

[numthreads(8, 8, 1)] void scene(uint3 t : SV_DispatchThreadID) {
    if (any(t.xy >= (uint2)Sz.xy)) return;
    float2 uv = (t.xy + 0.5 - P.yz) / Sz.xy;   // P.yz: sub-pixel nudge of the drawing (CLOSEUP)
    float3 de = float3(lerp(Tan.x, Tan.y, uv.x), lerp(Tan.z, Tan.w, uv.y), -1.0);   // axial distance = t
    float3 ro = mul(EyeToWorld, float4(0, 0, 0, 1)).xyz, rd = mul((float3x3)EyeToWorld, de);
    float tb = 1e30; float3 n = 0; int id = 0;
    if (rd.y < 0) { float tp = -ro.y / rd.y; if (tp < tb) { tb = tp; n = float3(0, 1, 0); id = 1; } }
    if (rd.z < 0) { float tw = (-15 - ro.z) / rd.z; float3 pw = ro + rd * tw; if (tw < tb && abs(pw.x) < 4 && pw.y < 4) { tb = tw; n = float3(0, 0, 1); id = 2; } }
    Box(ro, rd, float3(0, 0.5, -3), float3(0.5, 0.5, 0.5), 3, tb, n, id);
    Box(ro, rd, float3(-1.5, 1.0, -6), float3(0.7, 1.0, 0.7), 4, tb, n, id);
    Ball(ro, rd, float3(1.2 + P.w, 1.3, -2.0), 0.4, 5, tb, n, id);
    Pole(ro, rd, float2(0.25, -0.9), 0.03, 0.0, 2.2, 6, tb, n, id);
    if (Sz.z > 0.5) [loop] for (int k = 0; k < 70; k++) {   // a thicket: thin stems with leaves, swaying (Sz.w = time)
        float4 h = frac(sin(float4(k * 12.98 + 1, k * 78.23 + 2, k * 37.71 + 3, k * 5.13 + 4)) * 43758.5453);
        float2 at = float2(-0.6 + 3.1 * h.x + 0.02 * sin(Sz.w + h.w * 6.28), -1.75 - 1.6 * h.y);
        Pole(ro, rd, at, 0.004 + 0.006 * h.z, 0.0, 1.2 + h.w, 7, tb, n, id);
        [loop] for (int q = 0; q < 3; q++) Ball(ro, rd, float3(at.x + 0.05 * cos(k + q * 2.1), 0.9 + 0.25 * q + 0.3 * h.w, at.y + 0.05 * sin(k + q * 2.1)), 0.018 + 0.012 * h.z, 7, tb, n, id);
    }
    float3 c;
    if (id == 0) { c = lerp(float3(0.75, 0.85, 1.0), float3(0.25, 0.45, 0.85), saturate(normalize(rd).y * 2)); Col[t.xy] = float4(c, 1); Dep[t.xy] = 0; return; }
    float3 p = ro + rd * tb;
    if (id == 1) c = float3(0.45, 0.42, 0.35) * (0.75 + 0.25 * sin(p.x * 37) * sin(p.z * 41)) * Grid(p.xz, 2);
    else if (id == 2) c = float3(0.6, 0.55, 0.5) * Grid(p.xy, 1.5) * (0.8 + 0.2 * sin(p.x * 13 + p.y * 7));
    else if (id == 3) c = float3(0.8, 0.25, 0.2) * Grid(p.xy + p.zz, 6);
    else if (id == 4) c = float3(0.25, 0.35, 0.8) * Grid(p.xy + p.zx, 4);
    else if (id == 5) c = float3(0.2, 0.7, 0.3) * (0.6 + 0.4 * step(0.5, frac(p.y * 10))) * (0.8 + 0.2 * sin((p.x - P.w) * 61) * sin(p.z * 53));
    else if (id == 7) c = float3(0.75, 0.8, 0.85) * (0.6 + 0.4 * step(0.5, frac(p.y * 40))) + 0.35 * pow(saturate(dot(reflect(normalize(rd), n), normalize(float3(0.3, 0.7, 0.6)))), 12);
    else c = float3(0.9, 0.85, 0.2) * (0.6 + 0.4 * step(0.5, frac(p.y * 12)));
    c *= 0.4 + 0.6 * saturate(dot(n, normalize(float3(0.4, 0.8, 0.45))));
    Col[t.xy] = float4(c, 1);
    Dep[t.xy] = P.x / tb;
}
)HLSL";

template <class T> void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }

struct EyeTex {
    ID3D11Texture2D* col = nullptr; ID3D11Texture2D* dep = nullptr;
    ID3D11ShaderResourceView* colS = nullptr; ID3D11ShaderResourceView* depS = nullptr;
    ID3D11UnorderedAccessView* colU = nullptr; ID3D11UnorderedAccessView* depU = nullptr;
};

ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
ID3D11ComputeShader* g_scene = nullptr;
ID3D11Buffer* g_cb = nullptr;
float g_bush = 0, g_time = 0;   // the thicket on, its time
UINT W = 1142, H = 1224;
const float kNear = 0.05f;

bool make_eye(EyeTex& e) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    if (FAILED(g_dev->CreateTexture2D(&td, nullptr, &e.col))) return false;
    td.Format = DXGI_FORMAT_R32_FLOAT;
    if (FAILED(g_dev->CreateTexture2D(&td, nullptr, &e.dep))) return false;
    return SUCCEEDED(g_dev->CreateShaderResourceView(e.col, nullptr, &e.colS)) &&
           SUCCEEDED(g_dev->CreateShaderResourceView(e.dep, nullptr, &e.depS)) &&
           SUCCEEDED(g_dev->CreateUnorderedAccessView(e.col, nullptr, &e.colU)) &&
           SUCCEEDED(g_dev->CreateUnorderedAccessView(e.dep, nullptr, &e.depU));
}

void eye_to_world(const EyeView& v, float m[16]) {
    const float x = v.quat[0], y = v.quat[1], z = v.quat[2], w = v.quat[3];
    const float r[16] = {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), v.pos[0],
                         2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), v.pos[1],
                         2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y), v.pos[2],
                         0, 0, 0, 1};
    memcpy(m, r, sizeof(r));
}

void render(const EyeView& v, EyeTex& e, float jx = 0, float jy = 0, float ballDx = 0) {
    struct { float m[16]; float tan[4]; float sz[4]; float p[4]; } k{};
    eye_to_world(v, k.m);
    memcpy(k.tan, v.tan, sizeof(k.tan));
    k.sz[0] = float(W); k.sz[1] = float(H); k.sz[2] = g_bush; k.sz[3] = g_time; k.p[0] = kNear; k.p[1] = jx; k.p[2] = jy; k.p[3] = ballDx;
    g_ctx->UpdateSubresource(g_cb, 0, nullptr, &k, 0, 0);
    ID3D11UnorderedAccessView* u[2] = {e.colU, e.depU};
    g_ctx->CSSetShader(g_scene, nullptr, 0);
    g_ctx->CSSetConstantBuffers(0, 1, &g_cb);
    g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr);
    g_ctx->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
    ID3D11UnorderedAccessView* nu[2]{};
    g_ctx->CSSetUnorderedAccessViews(0, 2, nu, nullptr);
}

// head pose -> eye view (yaw about +Y, eye offset along the head's right axis)
EyeView eye(float hx, float hy, float hz, float yawDeg, int side, const float tan[4]) {
    EyeView v;
    const float a = yawDeg * 3.14159265f / 180.0f;
    v.quat[0] = 0; v.quat[1] = std::sin(a * 0.5f); v.quat[2] = 0; v.quat[3] = std::cos(a * 0.5f);
    const float off = side ? 0.0315f : -0.0315f;
    v.pos[0] = hx + std::cos(a) * off; v.pos[1] = hy; v.pos[2] = hz - std::sin(a) * off;
    memcpy(v.tan, tan, sizeof(v.tan));
    return v;
}

template <class T> bool read_back(ID3D11Texture2D* src, std::vector<T>& out, UINT texel) {
    D3D11_TEXTURE2D_DESC d{};
    src->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0;
    ID3D11Texture2D* st = nullptr;
    if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &st))) return false;
    g_ctx->CopyResource(st, src);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) { rel(st); return false; }
    out.resize(size_t(d.Width) * d.Height * texel / sizeof(T));
    for (UINT y = 0; y < d.Height; ++y)
        memcpy(reinterpret_cast<uint8_t*>(out.data()) + size_t(y) * d.Width * texel,
               static_cast<uint8_t*>(m.pData) + size_t(y) * m.RowPitch, size_t(d.Width) * texel);
    g_ctx->Unmap(st, 0);
    rel(st);
    return true;
}

float half_to_float(uint16_t h) {
    const uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, f = h & 1023;
    float v;
    if (e == 0) v = std::ldexp(float(f), -24);
    else if (e == 31) v = f ? NAN : INFINITY;
    else v = std::ldexp(float(f | 1024), int(e) - 25);
    return s ? -v : v;
}

void save_bmp(const std::string& path, const std::vector<uint8_t>& rgb) {   // rgb: W*H*3, top row first
    const UINT row = (W * 3 + 3) & ~3u;
    BITMAPFILEHEADER fh{}; BITMAPINFOHEADER ih{};
    fh.bfType = 0x4D42; fh.bfOffBits = sizeof(fh) + sizeof(ih); fh.bfSize = fh.bfOffBits + row * H;
    ih.biSize = sizeof(ih); ih.biWidth = LONG(W); ih.biHeight = LONG(H); ih.biPlanes = 1; ih.biBitCount = 24;
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") || !f) return;
    fwrite(&fh, sizeof(fh), 1, f); fwrite(&ih, sizeof(ih), 1, f);
    std::vector<uint8_t> line(row, 0);
    for (int y = int(H) - 1; y >= 0; --y) {
        for (UINT x = 0; x < W; ++x) {
            const uint8_t* p = &rgb[(size_t(y) * W + x) * 3];
            line[x * 3 + 0] = p[2]; line[x * 3 + 1] = p[1]; line[x * 3 + 2] = p[0];
        }
        fwrite(line.data(), row, 1, f);
    }
    fclose(f);
}

std::string g_outDir;

struct Truth { std::vector<uint8_t> rgba; std::vector<float> depth; std::vector<uint8_t> edge; };

bool score(const char* label, bvr::rebuild::Pipeline& p, const bvr::rebuild::Inputs& in, const Truth& tr, bool save) {
    ID3D11Query *dis = nullptr, *t0 = nullptr, *t1 = nullptr;
    D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    g_dev->CreateQuery(&qd, &dis);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    g_dev->CreateQuery(&qd, &t0); g_dev->CreateQuery(&qd, &t1);
    double gpuMs = -1;
    // warm-up run, then the timed one
    p.run(g_ctx, in);
    g_ctx->Begin(dis); g_ctx->End(t0);
    if (!p.run(g_ctx, in)) { printf("  %-34s RUN FAILED\n", label); return false; }
    g_ctx->End(t1); g_ctx->End(dis);
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
    while (g_ctx->GetData(dis, &dj, sizeof(dj), 0) == S_FALSE) {}
    UINT64 a = 0, b = 0;
    while (g_ctx->GetData(t0, &a, sizeof(a), 0) == S_FALSE) {}
    while (g_ctx->GetData(t1, &b, sizeof(b), 0) == S_FALSE) {}
    if (!dj.Disjoint && dj.Frequency) gpuMs = double(b - a) * 1000.0 / double(dj.Frequency);
    rel(dis); rel(t0); rel(t1);

    std::vector<uint16_t> out;
    if (!read_back(p.output_texture(), out, 8)) return false;
    double se = 0, edgeSum = 0, fillSum = 0;
    size_t bad = 0, edgeN = 0, cls[4]{};
    std::vector<uint8_t> rgb(size_t(W) * H * 3), diff(size_t(W) * H * 3), from(size_t(W) * H * 3);
    for (size_t i = 0; i < size_t(W) * H; ++i) {
        float e = 0;
        for (int ch = 0; ch < 3; ++ch) {
            float v = half_to_float(out[i * 4 + ch]);
            v = v < 0 ? 0 : v > 1 ? 1 : v;
            const float r = v * 255.0f, t = float(tr.rgba[i * 4 + ch]);
            rgb[i * 3 + ch] = uint8_t(r + 0.5f);
            e += std::fabs(r - t);
            se += double(r - t) * double(r - t);
        }
        e /= 3.0f;
        const int c = int(half_to_float(out[i * 4 + 3]) + 0.5f);
        cls[c < 0 ? 0 : c > 3 ? 3 : c]++;
        if (e > 24) ++bad;
        if (tr.edge[i]) { edgeSum += e; ++edgeN; }
        if (c == 3) fillSum += e;
        const uint8_t dv = uint8_t(e * 4 > 255 ? 255 : e * 4);
        diff[i * 3] = diff[i * 3 + 1] = diff[i * 3 + 2] = dv;
        static const uint8_t pal[4][3] = {{255, 0, 255}, {90, 90, 90}, {40, 120, 255}, {255, 160, 0}};
        for (int ch = 0; ch < 3; ++ch) from[i * 3 + ch] = uint8_t(pal[c < 0 ? 0 : c > 3 ? 3 : c][ch] * 0.6f + rgb[i * 3 + ch] * 0.4f);
    }
    const double n = double(W) * H;
    const double mse = se / (n * 3.0);
    const double psnr = mse > 0 ? 10.0 * std::log10(255.0 * 255.0 / mse) : 99.0;
    printf("  %-34s PSNR %5.2f  bad%% %5.2f  edge %5.2f  fillerr %5.2f  from %4.1f/%4.1f/%4.1f/%4.1f%%  gpu %.2f ms\n", label, psnr,
           100.0 * bad / n, edgeN ? edgeSum / edgeN : 0.0, cls[3] ? fillSum / cls[3] : 0.0, 100.0 * cls[1] / n, 100.0 * cls[2] / n,
           100.0 * cls[3] / n, 100.0 * cls[0] / n, gpuMs);
    if (save) {
        std::string base = g_outDir + "\\" + label;
        for (char& ch : base) if (ch == ' ' || ch == '+') ch = '_';
        save_bmp(base + "_rebuilt.bmp", rgb);
        save_bmp(base + "_diff.bmp", diff);
        save_bmp(base + "_from.bmp", from);
    }
    return true;
}


// ---- D3: the AKN rebuild moved into the core (core/rebuild/recon.cpp), scored on the same scene ----
// OpenXR eye (x right, y up, -z forward) -> D3D row-vector view with +z forward; lens = standard infinite (ndc z = 1 - near / z), so
// the scene's depth (near / distance) is read with `recon depthrev 1`.
void recon_view(const EyeView& v, float V[16]) {
    float m[16]; eye_to_world(v, m);              // column-vector eye -> world (rotation R, translation t)
    // row-vector view = [R^T rows] with flip of z: p_view = (p - t) * R * flipZ
    const float R[3][3] = {{m[0], m[1], m[2]}, {m[4], m[5], m[6]}, {m[8], m[9], m[10]}};   // R[i][j]: world i from eye j
    const float t[3] = {m[3], m[7], m[11]};
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) V[i * 4 + j] = R[i][j] * (j == 2 ? -1.0f : 1.0f);
    for (int j = 0; j < 3; ++j) { float s = 0; for (int i = 0; i < 3; ++i) s += t[i] * R[i][j]; V[12 + j] = -s * (j == 2 ? -1.0f : 1.0f); }
    V[3] = V[7] = V[11] = 0; V[15] = 1;
}
void recon_lens(const float tan[4], float P[16]) {
    const float l = tan[0], r = tan[1], u = tan[2], d = tan[3];
    for (int i = 0; i < 16; ++i) P[i] = 0;
    P[0] = 2.0f / (r - l); P[8] = -(r + l) / (r - l);
    P[5] = 2.0f / (u - d); P[9] = -(u + d) / (u - d);
    P[10] = 1.0f; P[11] = 1.0f; P[14] = -kNear;
}
bool score_rgba(const char* label, const std::vector<uint8_t>& out, double gpuMs, const Truth& tr, bool save);
bool score_recon(const char* label, ID3D11Texture2D* outTex, double gpuMs, const Truth& tr, bool save) {
    std::vector<uint8_t> out;
    if (!outTex || !read_back(outTex, out, 4)) { printf("  %-34s NO OUTPUT\n", label); return false; }
    return score_rgba(label, out, gpuMs, tr, save);
}
bool score_rgba(const char* label, const std::vector<uint8_t>& out, double gpuMs, const Truth& tr, bool save) {
    double se = 0, edgeSum = 0, band = 0; size_t bad = 0, edgeN = 0, bandN = 0;
    std::vector<uint8_t> rgb(size_t(W) * H * 3), diff(size_t(W) * H * 3);
    for (size_t i = 0; i < size_t(W) * H; ++i) {
        float e = 0;
        for (int ch = 0; ch < 3; ++ch) {
            const float r = out[i * 4 + ch], t = tr.rgba[i * 4 + ch];
            rgb[i * 3 + ch] = out[i * 4 + ch]; e += std::fabs(r - t); se += double(r - t) * double(r - t);
        }
        e /= 3.0f;
        if (e > 24) ++bad;
        { const float u = float(i % W) / W; if (u > 0.76f && u < 0.90f) { band += e; ++bandN; } }
        if (tr.edge[i]) { edgeSum += e; ++edgeN; }
        diff[i * 3] = diff[i * 3 + 1] = diff[i * 3 + 2] = uint8_t(e * 4 > 255 ? 255 : e * 4);
    }
    const double n = double(W) * H, mse = se / (n * 3.0), psnr = mse > 0 ? 10.0 * std::log10(255.0 * 255.0 / mse) : 99.0;
    printf("  %-34s PSNR %5.2f  bad%% %5.2f  edge %5.2f  border %5.2f  gpu %.2f ms\n", label, psnr, 100.0 * bad / n, edgeN ? edgeSum / edgeN : 0.0, band / (bandN ? bandN : 1), gpuMs);
    if (save) {
        std::string base = g_outDir + "\\" + label;
        for (char& ch : base) if (ch == ' ' || ch == '+') ch = '_';
        save_bmp(base + "_rebuilt.bmp", rgb); save_bmp(base + "_diff.bmp", diff);
    }
    return true;
}
// one rebuild of the right eye: first the right eye's previous real frame is "drawn" (kept as its history), then the left is drawn
bool run_recon(const char* label, const EyeView& L, const EyeView& R, const EyeView& Rprev, EyeTex& left, EyeTex& hist, const Truth& tr, bool save) {
    float VL[16], VR[16], VRp[16], PL[16], PR[16];
    recon_view(L, VL); recon_view(R, VR); recon_view(Rprev, VRp); recon_lens(L.tan, PL); recon_lens(R.tan, PR);
    ID3D11Texture2D* oc = nullptr; ID3D11Resource* od = nullptr;
    vrc_recon_forget();
    if (!vrc_recon_build(g_ctx, 1, hist.col, hist.dep, VRp, PR, VL, PL, &oc, &od)) { printf("  %-34s history step FAILED\n", label); return false; }
    vrc_recon_build(g_ctx, 0, left.col, left.dep, VL, PL, VR, PR, &oc, &od);   // warm-up (pipelines, first-use costs)
    vrc_recon_forget();
    vrc_recon_build(g_ctx, 1, hist.col, hist.dep, VRp, PR, VL, PL, &oc, &od);
    ID3D11Query *dis = nullptr, *t0 = nullptr, *t1 = nullptr;
    D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}; g_dev->CreateQuery(&qd, &dis);
    qd.Query = D3D11_QUERY_TIMESTAMP; g_dev->CreateQuery(&qd, &t0); g_dev->CreateQuery(&qd, &t1);
    g_ctx->Begin(dis); g_ctx->End(t0);
    const bool ok = vrc_recon_build(g_ctx, 0, left.col, left.dep, VL, PL, VR, PR, &oc, &od);
    g_ctx->End(t1); g_ctx->End(dis);
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{}; UINT64 a = 0, b = 0;
    while (g_ctx->GetData(dis, &dj, sizeof(dj), 0) == S_FALSE) {}
    while (g_ctx->GetData(t0, &a, sizeof(a), 0) == S_FALSE) {}
    while (g_ctx->GetData(t1, &b, sizeof(b), 0) == S_FALSE) {}
    const double ms = (!dj.Disjoint && dj.Frequency) ? double(b - a) * 1000.0 / double(dj.Frequency) : -1;
    rel(dis); rel(t0); rel(t1);
    if (!ok) { printf("  %-34s RUN FAILED\n", label); return false; }
    return score_recon(label, oc, ms, tr, save);
}
// ---- D3: the same rebuild through the D3D12 runner (core/rebuild/recon12.cpp), fed the same pictures (uploaded from the CPU) ----
using Microsoft::WRL::ComPtr;
struct D12 {
    ComPtr<ID3D12Device> dev; ComPtr<ID3D12CommandQueue> q; ComPtr<ID3D12CommandAllocator> a; ComPtr<ID3D12GraphicsCommandList> l;
    ComPtr<ID3D12Fence> f; UINT64 v = 0;
    bool init() {
        if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev)))) return false;
        D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        return SUCCEEDED(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&q))) &&
               SUCCEEDED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a))) &&
               SUCCEEDED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, a.Get(), nullptr, IID_PPV_ARGS(&l))) &&
               SUCCEEDED(l->Close()) && SUCCEEDED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&f)));
    }
    void wait() { q->Signal(f.Get(), ++v); HANDLE e = CreateEventW(nullptr, FALSE, FALSE, nullptr); f->SetEventOnCompletion(v, e); WaitForSingleObject(e, 5000); CloseHandle(e); }
    // texture in COMMON filled from rows (texel bytes each)
    ComPtr<ID3D12Resource> upload(const void* data, DXGI_FORMAT fmt, UINT texel) {
        D3D12_HEAP_PROPERTIES def{D3D12_HEAP_TYPE_DEFAULT}, up{D3D12_HEAP_TYPE_UPLOAD};
        D3D12_RESOURCE_DESC td{}; td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; td.Width = W; td.Height = H; td.DepthOrArraySize = 1;
        td.MipLevels = 1; td.Format = fmt; td.SampleDesc.Count = 1;
        ComPtr<ID3D12Resource> t, b;
        if (FAILED(dev->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&t)))) return nullptr;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{}; UINT64 total = 0;
        dev->GetCopyableFootprints(&td, 0, 1, 0, &fp, nullptr, nullptr, &total);
        D3D12_RESOURCE_DESC bd{}; bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = total; bd.Height = 1; bd.DepthOrArraySize = 1;
        bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(dev->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&b)))) return nullptr;
        uint8_t* m = nullptr; b->Map(0, nullptr, (void**)&m);
        for (UINT y = 0; y < H; ++y) memcpy(m + fp.Offset + size_t(y) * fp.Footprint.RowPitch, (const uint8_t*)data + size_t(y) * W * texel, size_t(W) * texel);
        b->Unmap(0, nullptr);
        a->Reset(); l->Reset(a.Get(), nullptr);
        D3D12_TEXTURE_COPY_LOCATION dst{t.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX}, src{b.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        dst.SubresourceIndex = 0; src.PlacedFootprint = fp;
        l->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        D3D12_RESOURCE_BARRIER x{}; x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; x.Transition.pResource = t.Get();
        x.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; x.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
        x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; l->ResourceBarrier(1, &x);
        l->Close(); ID3D12CommandList* c = l.Get(); q->ExecuteCommandLists(1, &c); wait();
        return t;
    }
    bool read(ID3D12Resource* t, std::vector<uint8_t>& out) {
        const D3D12_RESOURCE_DESC td = t->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{}; UINT64 total = 0;
        dev->GetCopyableFootprints(&td, 0, 1, 0, &fp, nullptr, nullptr, &total);
        D3D12_HEAP_PROPERTIES rb{D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC bd{}; bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = total; bd.Height = 1; bd.DepthOrArraySize = 1;
        bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> b;
        if (FAILED(dev->CreateCommittedResource(&rb, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&b)))) return false;
        a->Reset(); l->Reset(a.Get(), nullptr);
        D3D12_TEXTURE_COPY_LOCATION dst{b.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT}, src{t, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        dst.PlacedFootprint = fp; src.SubresourceIndex = 0;
        l->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        l->Close(); ID3D12CommandList* c = l.Get(); q->ExecuteCommandLists(1, &c); wait();
        uint8_t* m = nullptr; b->Map(0, nullptr, (void**)&m);
        out.resize(size_t(W) * H * 4);
        for (UINT y = 0; y < H; ++y) memcpy(out.data() + size_t(y) * W * 4, m + fp.Offset + size_t(y) * fp.Footprint.RowPitch, size_t(W) * 4);
        b->Unmap(0, nullptr);
        return true;
    }
};
bool run_recon12(const char* label, const EyeView& L, const EyeView& R, const EyeView& Rprev, EyeTex& left, EyeTex& hist, const Truth& tr, bool save) {
    static D12 d; static bvr::rebuild::Recon12 rc; static bool ready = false;
    if (!ready) {
        std::string e;
        if (!d.init() || !rc.initialize(d.dev.Get(), d.q.Get(), e)) { printf("  %-34s D3D12 SETUP FAILED %s\n", label, e.c_str()); return false; }
        ready = true;
    }
    std::vector<uint8_t> lc, hc; std::vector<float> ld, hd;
    read_back(left.col, lc, 4); read_back(left.dep, ld, 4); read_back(hist.col, hc, 4); read_back(hist.dep, hd, 4);
    auto Lc = d.upload(lc.data(), DXGI_FORMAT_R8G8B8A8_UNORM, 4), Ld = d.upload(ld.data(), DXGI_FORMAT_R32_FLOAT, 4);
    auto Hc = d.upload(hc.data(), DXGI_FORMAT_R8G8B8A8_UNORM, 4), Hd = d.upload(hd.data(), DXGI_FORMAT_R32_FLOAT, 4);
    if (!Lc || !Ld || !Hc || !Hd) { printf("  %-34s UPLOAD FAILED\n", label); return false; }
    float VL[16], VR[16], VRp[16], PL[16], PR[16];
    recon_view(L, VL); recon_view(R, VR); recon_view(Rprev, VRp); recon_lens(L.tan, PL); recon_lens(R.tan, PR);
    double dVL[16], dVR[16], dVRp[16], dPL[16], dPR[16];
    for (int i = 0; i < 16; ++i) { dVL[i] = VL[i]; dVR[i] = VR[i]; dVRp[i] = VRp[i]; dPL[i] = PL[i]; dPR[i] = PR[i]; }
    rc.forget();
    rc.run(1, Hc.Get(), Hd.Get(), dVRp, dPR, dPR, dVL, dPL, false);
    ID3D12Resource* out = rc.run(0, Lc.Get(), Ld.Get(), dVL, dPL, dPL, dVR, dPR, false);
    rc.drain();
    std::vector<uint8_t> px;
    if (!out || !d.read(out, px)) { printf("  %-34s RUN FAILED\n", label); return false; }
    return score_rgba(label, px, -1, tr, save);
}


// ---- CLOSEUP (2026-12-24, Valhalla: ghosting on close-up objects): the head 0.3 - 0.5 m from a ball, an UPSCALED game: the picture is smooth
// (16 sub-pixel drawings averaged = what a good upscaler gives), the depth is 2/3 size and nudged differently every frame. Truth = the same
// kind of picture drawn for the rebuilt eye. "edge" (within 3 px of a depth edge) is where close-up ghosting lives.
struct Pic { std::vector<uint8_t> rgba; std::vector<float> dep; std::vector<uint32_t> obj; float jx = 0, jy = 0; };
bool closeup(int only) {   // only = one case (run them side by side), -1 all
    const UINT FW = W, FH = H, DW = (W * 2 / 3) & ~1u, DH = (H * 2 / 3) & ~1u;
    EyeTex full, low;
    if (!make_eye(full)) return false;
    W = DW; H = DH; const bool lowOk = make_eye(low); W = FW; H = FH;
    if (!lowOk) return false;
    auto smooth = [&](const EyeView& v, float ball, std::vector<uint8_t>& out) {
        std::vector<uint32_t> sum(size_t(W) * H * 4, 0); std::vector<uint8_t> one;
        for (int i = 0; i < 16; ++i) {
            render(v, full, (i % 4 + 0.5f) / 4 - 0.5f, (i / 4 + 0.5f) / 4 - 0.5f, ball); read_back(full.col, one, 4);
            for (size_t k = 0; k < one.size(); ++k) sum[k] += one[k];
        }
        out.resize(sum.size()); for (size_t k = 0; k < sum.size(); ++k) out[k] = uint8_t((sum[k] + 8) / 16);
    };
    auto take = [&](const EyeView& v, float jx, float jy, float ball) {
        Pic p; p.jx = jx; p.jy = jy; smooth(v, ball, p.rgba);
        W = DW; H = DH; render(v, low, jx, jy, ball); read_back(low.dep, p.dep, 4); W = FW; H = FH; return p;
    };
    D12 d; bvr::rebuild::Recon12 rc; std::string e;
    if (!d.init() || !rc.initialize(d.dev.Get(), d.q.Get(), e)) { printf("  CLOSEUP D3D12 SETUP FAILED %s\n", e.c_str()); return false; }
    const float tanL[4] = {-1.20f, 0.95f, 1.00f, -1.10f}, tanR[4] = {-0.95f, 1.20f, 1.00f, -1.10f};
    struct Case { const char* name; float dx, dz, yaw, ball; float bush = 0, sway = 0; } cases[] = {{"near still", 0, 0, 0, 0}, {"near walk + turn", 0.008f, -0.012f, 0.8f, 0}, {"near object moves", 0, 0, 0, 0.02f}, {"near object moves + walk", 0.008f, -0.012f, 0.8f, 0.02f}, {"thicket still", 0, 0, 0, 0, 1, 0}, {"thicket sways", 0, 0, 0, 0, 1, 0.06f}, {"thicket walk + turn", 0.006f, -0.01f, 0.8f, 0, 1, 0.06f}, {"thicket fast turn", 0.004f, 0, 2.5f, 0, 1, 0.06f}};
    struct Cfg { const char* label; int land, hid, sub, dej, obj = 0, eh = 0, own = 0, room = 6, se = 0, seam = 0; } cfgs[] = {{"before", 75, 0, 0, 0}, {"land 125", 125, 0, 0, 0}, {"hidnear 1", 75, 1, 0, 0}, {"hidnear 2", 75, 2, 0, 0},
        {"subcell", 75, 0, 1, 0}, {"dejit", 75, 0, 0, 1}, {"subcell+dejit", 75, 0, 1, 1}, {"all, hidnear 1", 125, 1, 1, 1}, {"all, hidnear 2", 125, 2, 1, 1}, {"objmove", 75, 0, 0, 0, 1}, {"obj + edgehist", 75, 0, 0, 0, 1, 1}, {"NEW", 75, 1, 1, 1, 1, 1}, {"search", 75, 1, 1, 1, 1, 1, 0, 6, 1}, {"own 60", 75, 1, 1, 1, 1, 1, 60}, {"own 60 + search", 75, 1, 1, 1, 1, 1, 60, 6, 1}, {"own 60 + search + seam", 75, 1, 1, 1, 1, 1, 60, 6, 1, 120}};
    const float J[4][2] = {{-0.469f, 0.352f}, {0.0625f, -0.426f}, {0.3125f, -0.093f}, {-0.22f, -0.463f}};
    for (const Case& cs : cases) {
        if (only >= 0 && &cs != &cases[only & 7]) continue;
        printf(" case: %s\n", cs.name);
        g_bush = cs.bush;
        struct Shot { Pic hist, left; Truth tr; EyeView L, R, Rp; } shots[2];
        for (int q = 0; q < 2; ++q) {   // two nudge pairs, scored one after the other
            Shot& h = shots[q];
            const float bx = 0.95f + 0.1f * q, bz = -1.28f;   // 0.35 - 0.4 m from the ball's front
            h.L = eye(bx + cs.dx, 1.36f, bz + cs.dz, -cs.yaw, 0, tanL); h.R = eye(bx + cs.dx, 1.36f, bz + cs.dz, -cs.yaw, 1, tanR); h.Rp = eye(bx, 1.36f, bz, 0, 1, tanR);
            g_time = 1.0f; h.hist = take(h.Rp, J[q * 2][0], J[q * 2][1], 0); g_time = 1.0f + cs.sway; h.left = take(h.L, J[q * 2 + 1][0], J[q * 2 + 1][1], cs.ball);
            smooth(h.R, cs.ball, h.tr.rgba); render(h.R, full, 0, 0, cs.ball); read_back(full.dep, h.tr.depth, 4);
            h.tr.edge.assign(size_t(W) * H, 0);
            for (UINT y = 3; y + 3 < H; ++y) for (UINT x = 3; x + 3 < W; ++x) {
                const float a = h.tr.depth[size_t(y) * W + x], b = h.tr.depth[size_t(y) * W + x + 1], c = h.tr.depth[size_t(y + 1) * W + x], m = std::fmax(a, std::fmax(b, c));
                if (m > 0 && (std::fabs(a - b) > 0.1f * m || std::fabs(a - c) > 0.1f * m)) for (int j = -3; j <= 3; ++j) for (int i = -3; i <= 3; ++i) h.tr.edge[size_t(y + j) * W + x + i] = 1;
            }
        }
        for (const Cfg& c : cfgs) for (int q = 0; q < 2; ++q) {
            char t[40];
            vrc_recon_cmd("recon 1"); vrc_recon_cmd("recon preset 2"); vrc_recon_cmd("recon depthrev 1"); vrc_recon_cmd("recon unitm 1"); vrc_recon_cmd("recon rimpx 5");
            snprintf(t, 40, "recon land %d", c.land); vrc_recon_cmd(t); snprintf(t, 40, "recon hidnear %d", c.hid); vrc_recon_cmd(t);
            snprintf(t, 40, "recon subcell %d", c.sub); vrc_recon_cmd(t); snprintf(t, 40, "recon dejit %d", c.dej); vrc_recon_cmd(t);
            snprintf(t, 40, "recon edgehist %d", c.eh); vrc_recon_cmd(t); snprintf(t, 40, "recon own %d", c.own); vrc_recon_cmd(t); snprintf(t, 40, "recon ownroom %d", c.room); vrc_recon_cmd(t); snprintf(t, 40, "recon search %d", c.se); vrc_recon_cmd(t); snprintf(t, 40, "recon seam %d", c.seam); vrc_recon_cmd(t);
            const Shot& h = shots[q];
            auto up = [&](const Pic& p, ComPtr<ID3D12Resource>& col, ComPtr<ID3D12Resource>& dep) {
                col = d.upload(p.rgba.data(), DXGI_FORMAT_R8G8B8A8_UNORM, 4); W = DW; H = DH; dep = d.upload(p.dep.data(), DXGI_FORMAT_R32_FLOAT, 4); W = FW; H = FH; };
            ComPtr<ID3D12Resource> hc, hd, lc, ld, ho; up(h.hist, hc, hd); up(h.left, lc, ld);
            if (c.obj && cs.ball != 0) {   // the game's object motion in the old picture: the ball moved as fast in the tick before
                float m[16]; eye_to_world(h.Rp, m); std::vector<uint32_t> o(size_t(DW) * DH, 0); const float* tn = h.Rp.tan;
                for (UINT y = 0; y < DH; ++y) for (UINT x = 0; x < DW; ++x) {
                    const float dp = h.hist.dep[size_t(y) * DW + x]; if (dp <= 0) continue;
                    const float z = kNear / dp, u = (x + 0.5f - h.hist.jx) / DW, v = (y + 0.5f - h.hist.jy) / DH;
                    const float e3[3] = {(tn[0] + (tn[1] - tn[0]) * u) * z, (tn[2] + (tn[3] - tn[2]) * v) * z, -z};
                    float w[3]; for (int r = 0; r < 3; ++r) w[r] = m[r * 4] * e3[0] + m[r * 4 + 1] * e3[1] + m[r * 4 + 2] * e3[2] + m[r * 4 + 3];
                    const float bx = w[0] - 1.2f, by = w[1] - 1.3f, bz = w[2] + 2.0f; if (std::fabs(std::sqrt(bx * bx + by * by + bz * bz) - 0.4f) > 0.01f) continue;
                    const float du = cs.ball / z / (tn[1] - tn[0]);   // yaw 0 in the old picture: sideways only
                    int ex; const float f = std::frexp(du, &ex); o[size_t(y) * DW + x] = uint32_t(((ex + 14) << 10) | (int(f * 2048) & 1023));
                }
                W = DW; H = DH; ho = d.upload(o.data(), DXGI_FORMAT_R16G16_FLOAT, 4); W = FW; H = FH;
            }
            auto mats = [&](const EyeView& v, float jx, float jy, double V[16], double P[16], double PJ[16]) {
                float fv[16], fp[16]; recon_view(v, fv); recon_lens(v.tan, fp);
                for (int i = 0; i < 16; ++i) { V[i] = fv[i]; P[i] = PJ[i] = fp[i]; }
                PJ[8] += 2.0 * jx / DW; PJ[9] -= 2.0 * jy / DH; };
            double VL[16], PL[16], PLJ[16], VR[16], PR[16], PRJ[16], VH[16], PH[16], PHJ[16];
            mats(h.L, h.left.jx, h.left.jy, VL, PL, PLJ); mats(h.R, 0, 0, VR, PR, PRJ); mats(h.Rp, h.hist.jx, h.hist.jy, VH, PH, PHJ);
            rc.forget(); rc.run(1, hc.Get(), hd.Get(), VH, PHJ, PH, VL, PL, true, ho.Get());
            ID3D12Resource* out = rc.run(0, lc.Get(), ld.Get(), VL, PLJ, PL, VR, PR, true); rc.drain();
            std::vector<uint8_t> px; if (!out || !d.read(out, px)) { printf("  %-34s RUN FAILED\n", c.label); return false; }
            char label[96]; snprintf(label, sizeof label, "%s, %s #%d", cs.name, c.label, q); score_rgba(label, px, -1, h.tr, q == 0);
        }
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    bool warp = false, onlyClose = false; int closeCase = -1;
    int nums = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--warp") == 0) warp = true;
        else if (strcmp(argv[i], "--closeup") == 0) { onlyClose = true; if (i + 1 < argc && argv[i + 1][0] != '-') closeCase = atoi(argv[++i]); }
        else if (nums == 0) { W = UINT(atoi(argv[i])); ++nums; }
        else if (nums == 1) { H = UINT(atoi(argv[i])); ++nums; }
    }
    char exe[MAX_PATH]{};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    g_outDir = exe;
    g_outDir = g_outDir.substr(0, g_outDir.find_last_of("\\/")) + "\\rebuild_out";
    CreateDirectoryA(g_outDir.c_str(), nullptr);

    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1,
                                 D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx))) {
        printf("REBUILD TEST FAIL: no D3D11 device\n");
        return 1;
    }
    ID3DBlob *code = nullptr, *err = nullptr;
    if (FAILED(D3DCompile(kScene, sizeof(kScene) - 1, "scene", nullptr, nullptr, "scene", "cs_5_0", 0, 0, &code, &err))) {
        printf("REBUILD TEST FAIL: scene shader: %s\n", err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
        return 1;
    }
    g_dev->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &g_scene);
    rel(code); rel(err);
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 112; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    g_dev->CreateBuffer(&bd, nullptr, &g_cb);

    if (onlyClose) { const bool good = closeup(closeCase); printf(good ? "CLOSEUP TEST PASS (scores are the result)\n" : "CLOSEUP TEST FAIL\n"); return good ? 0 : 1; }
    bvr::rebuild::Pipeline pipe;
    std::string perr;
    if (!pipe.create(g_dev, &perr)) {
        printf("REBUILD TEST FAIL: %s\n", perr.c_str());
        return 1;
    }

    // Quest-3-like asymmetric lenses (each eye wider on its outer side)
    const float tanL[4] = {-1.20f, 0.95f, 1.00f, -1.10f}, tanR[4] = {-0.95f, 1.20f, 1.00f, -1.10f};
    struct Case { const char* name; float dx, yaw; } cases[] = {
        {"still head", 0.0f, 0.0f},
        {"turning 1 deg + 2 cm per tick", 0.02f, 1.0f},
    };
    printf("REBUILD TEST %ux%u on %s; rebuilt RIGHT eye vs its true picture\n", W, H, warp ? "WARP" : "the GPU");
    EyeTex left, right, hist;
    if (!make_eye(left) || !make_eye(right) || !make_eye(hist)) { printf("REBUILD TEST FAIL: textures\n"); return 1; }

    bool ok = true;
    double firstPsnr = 0;
    for (int ci = 0; ci < 2; ++ci) {
        const Case& cs = cases[ci];
        const EyeView L = eye(cs.dx, 1.6f, 0, -cs.yaw, 0, tanL), R = eye(cs.dx, 1.6f, 0, -cs.yaw, 1, tanR);
        const EyeView Rprev = eye(0, 1.6f, 0, 0, 1, tanR);
        render(L, left); render(R, right); render(Rprev, hist);
        Truth tr;
        read_back(right.col, tr.rgba, 4);
        read_back(right.dep, tr.depth, 4);
        tr.edge.assign(size_t(W) * H, 0);
        for (UINT y = 3; y + 3 < H; ++y)
            for (UINT x = 3; x + 3 < W; ++x) {
                const float d = tr.depth[size_t(y) * W + x];   // near / distance
                const float a = tr.depth[size_t(y) * W + x + 1], b = tr.depth[size_t(y + 1) * W + x];
                const float m = std::fmax(d, std::fmax(a, b));
                if (m > 0 && (std::fabs(d - a) > 0.1f * m || std::fabs(d - b) > 0.1f * m))
                    for (int j = -3; j <= 3; ++j)
                        for (int i = -3; i <= 3; ++i) tr.edge[size_t(y + j) * W + x + i] = 1;
            }
        if (ci == 1) {
            std::vector<uint8_t> rgb(size_t(W) * H * 3);
            for (size_t i = 0; i < size_t(W) * H; ++i) for (int ch = 0; ch < 3; ++ch) rgb[i * 3 + ch] = tr.rgba[i * 4 + ch];
            save_bmp(g_outDir + "\\truth_right.bmp", rgb);
        }
        bvr::rebuild::Inputs in;
        in.drawn = {left.colS, left.depS, W, H, L};
        in.history = {hist.colS, hist.depS, W, H, Rprev};
        in.other = R;
        in.depth_kind = bvr::rebuild::DepthKind::ReversedInfinite;
        in.near_z = kNear;
        printf(" case: %s\n", cs.name);
        struct Cfg { const char* label; const char* cmds[4]; } cfgs[] = {
            {"move only", {"real off", "fill off", "seam off", "sharpen off"}},
            {"move + fill", {"real off", "fill background", "seam off", "sharpen off"}},
            {"move + history + fill", {"real history", "fill background", "seam off", "sharpen off"}},
            {"default (+ seam soften)", {"real history", "fill background", "seam soften", "sharpen off"}},
            {"default + sharpen", {"real history", "fill background", "seam soften", "sharpen light"}},
        };
        for (auto& cfg : cfgs) {
            for (const char* c : cfg.cmds) pipe.command(c);
            char label[96];
            snprintf(label, sizeof(label), "%s%s", ci ? "turn " : "still ", cfg.label);
            if (!score(label, pipe, in, tr, ci == 1)) ok = false;
        }
        // D3: the moved AKN rebuild ("recon"), its defaults and a few of its switches
        {
            const char* rc[][3] = {
                {"recon default (Balanced rules)", "", ""},
                {"recon no history", "recon history 0", ""},
                {"recon no RIM", "recon rim 0", ""},
                {"recon gapfill 1", "recon gapfill 1", ""},
            };
            for (auto& r : rc) {
                vrc_recon_cmd("recon 1"); vrc_recon_cmd("recon post 0"); vrc_recon_cmd("recon depthrev 1"); vrc_recon_cmd("recon unitm 1");
                vrc_recon_cmd("recon history 1"); vrc_recon_cmd("recon rim 3"); vrc_recon_cmd("recon gapfill 3");
                if (r[1][0]) vrc_recon_cmd(r[1]);
                char label[96];
                snprintf(label, sizeof(label), "%s%s", ci ? "turn " : "still ", r[0]);
                if (!run_recon(label, L, R, Rprev, left, hist, tr, ci == 1)) ok = false;
            }
            vrc_recon_cmd("recon history 1"); vrc_recon_cmd("recon rim 3"); vrc_recon_cmd("recon gapfill 3");
            char l12[96]; snprintf(l12, sizeof(l12), "%srecon D3D12 runner (default)", ci ? "turn " : "still ");
            if (!run_recon12(l12, L, R, Rprev, left, hist, tr, ci == 1)) ok = false;
        }
        pipe.command("default");
        if (ci == 0) firstPsnr = 0;
    }
    (void)firstPsnr;
    printf("%s\npictures: %s\n", pipe.list().c_str(), g_outDir.c_str());
    printf(ok ? "REBUILD TEST PASS (scores above are the result; PASS = everything ran)\n" : "REBUILD TEST FAIL\n");
    return ok ? 0 : 1;
}

// the core log goes to the console here (no game, no data folder)
namespace bvr::log { void write(const char* fmt, ...) { va_list a; va_start(a, fmt); printf("    [log] "); vprintf(fmt, a); printf("\n"); va_end(a); } }
