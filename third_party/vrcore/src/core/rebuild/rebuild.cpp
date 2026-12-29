// vrcore Stereo Rebuild - see rebuild.h. Written fresh; the lessons (not the code) come from our Odyssey RECON work
// (acodysseyvr/src/recon.cpp: nearest-wins splat, edge pixels follow their colour, halo pixels kept off the background,
// own last frame before any invented pixel) and the Framework's Stereo_Recon_v2.pdf.
#include "rebuild.h"

#include <d3dcompiler.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace bvr::rebuild {
namespace {

const char kHlsl[] = R"HLSL(
#pragma pack_matrix(row_major)
cbuffer C : register(b0) {
    float4x4 DtoO;   // drawn eye space -> other eye space
    float4x4 OtoD;
    float4x4 HtoO;   // history eye space (the other eye's last real frame) -> other eye space now
    float4x4 OtoH;
    float4 TanD; float4 TanO; float4 TanH;   // l r u d
    float4 SzD;  float4 SzO;  float4 SzH;    // w h 1/w 1/h
    float4 Fmt;      // depth kind, near, far, units -> metres
    float4 Opt;      // fill reach px, edge tolerance, sharpen amount, sky metres
};
static const uint  NONE = 0xFFFFFFFFu;
static const float SKY = 1e30;

Texture2D<float>    RawDepth : register(t0);
Texture2D<float>    SrcD     : register(t1);   // metres map of the source picture (drawn or history)
Texture2D<float4>   SrcC     : register(t2);   // source picture colour
Texture2D<float4>   Cur      : register(t3);   // rebuilt picture so far
Texture2D<float>    CurD     : register(t4);   // rebuilt depth so far (metres, 0 = nothing)
RWTexture2D<float>  Metres   : register(u0);
RWTexture2D<uint>   Key      : register(u1);
RWTexture2D<float4> Nxt      : register(u2);
RWTexture2D<float>  OutD     : register(u3);

float3 Dir(float2 uv, float4 tn) { return float3(lerp(tn.x, tn.y, uv.x), lerp(tn.z, tn.w, uv.y), -1.0); }
float3 Proj(float3 p, float4 tn) {   // uv + distance along the axis
    float z = -p.z; float2 t = p.xy / z;
    return float3((t.x - tn.x) / (tn.y - tn.x), (t.y - tn.z) / (tn.w - tn.z), z);
}
bool IsSky(float z) { return z >= SKY * 0.5; }
bool Near(float a, float b, float tol) {
    if (IsSky(a) || IsSky(b)) return IsSky(a) && IsSky(b);
    return abs(a - b) <= tol * max(a, b);
}

// ---- slot 1: depth -> metres
float ToMetres(float d) {
    float k = Fmt.x, n = Fmt.y, f = Fmt.z, z;
    if (k < 0.5)      z = d;
    else if (k < 1.5) z = d >= 1.0 ? SKY : n * f / (f - d * (f - n));
    else if (k < 2.5) z = d <= 0.0 ? SKY : n * f / (d * (f - n) + n);
    else              z = d <= 0.0 ? SKY : n / d;
    if (IsSky(z)) return SKY;
    z *= Fmt.w;
    return z >= Opt.w ? SKY : z;
}
[numthreads(8, 8, 1)] void depth_d(uint3 t : SV_DispatchThreadID) {
    if (any(t.xy >= (uint2)SzD.xy)) return;
    Metres[t.xy] = ToMetres(RawDepth.Load(int3(t.xy, 0)));
}
[numthreads(8, 8, 1)] void depth_h(uint3 t : SV_DispatchThreadID) {
    if (any(t.xy >= (uint2)SzH.xy)) return;
    Metres[t.xy] = ToMetres(RawDepth.Load(int3(t.xy, 0)));
}

// ---- slot 2/3: splat (one thread per source pixel), nearest distance wins in the other eye's key map
void Splat(uint2 t, float4x4 M, float4 tanS, float4 szS) {
    if (any(t >= (uint2)szS.xy)) return;
    float z = SrcD.Load(int3(t, 0));
    if (!(z > 0.0)) return;
    float3 d = Dir((t + 0.5) * szS.zw, tanS), po; float key;
    if (IsSky(z)) { po = mul((float3x3)M, d); key = SKY; }
    else          { po = mul(M, float4(d * z, 1.0)).xyz; key = -po.z; }
    if (po.z >= -1e-6) return;   // behind the other eye
    float3 pr = Proj(po, TanO);
    int2 q0 = int2(floor(pr.xy * SzO.xy - 0.5));
    uint k = asuint(key), was;
    [unroll] for (int j = 0; j < 4; j++) {
        int2 q = q0 + int2(j & 1, j >> 1);
        if (q.x >= 0 && q.y >= 0 && q.x < (int)SzO.x && q.y < (int)SzO.y) InterlockedMin(Key[q], k, was);
    }
}
[numthreads(8, 8, 1)] void splat_d(uint3 t : SV_DispatchThreadID) { Splat(t.xy, DtoO, TanD, SzD); }
[numthreads(8, 8, 1)] void splat_h(uint3 t : SV_DispatchThreadID) { Splat(t.xy, HtoO, TanH, SzH); }

// colour of the source picture at uv, only from texels whose own distance agrees with the expected one
float4 Fetch(float2 uv, float zexp, float4 szS) {
    float2 px = uv * szS.xy - 0.5; int2 i0 = int2(floor(px)); float2 f = px - i0;
    float3 acc = 0; float wsum = 0, best = 1e30; float3 bestc = 0;
    [unroll] for (int j = 0; j < 4; j++) {
        int2 o = int2(j & 1, j >> 1);
        int2 p = clamp(i0 + o, int2(0, 0), int2(szS.xy) - 1);
        float z = SrcD.Load(int3(p, 0)); float3 c = SrcC.Load(int3(p, 0)).rgb;
        float w = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y);
        float rel = (IsSky(z) && IsSky(zexp)) ? 0.0 : (IsSky(z) || IsSky(zexp) || !(z > 0.0)) ? 1e9 : abs(z - zexp) / zexp;
        if (rel <= Opt.y) { acc += c * w; wsum += w; }
        if (rel < best) { best = rel; bestc = c; }
    }
    if (wsum > 1e-4) return float4(acc / wsum, 1.0);
    if (best <= Opt.y * 4.0) return float4(bestc, 1.0);
    return 0;
}
float4 Resolve(int2 q, float4x4 M, float4 tanS, float4 szS, out float zOut) {
    zOut = 0;
    uint k = Key[q];
    if (k == NONE) return 0;
    float z = asfloat(k);
    float3 d = Dir((q + 0.5) * SzO.zw, TanO), ps; float zexp;
    if (IsSky(z)) { ps = mul((float3x3)M, d); zexp = SKY; }
    else          { ps = mul(M, float4(d * z, 1.0)).xyz; zexp = -ps.z; }
    if (ps.z >= -1e-6) return 0;
    float4 c = Fetch(Proj(ps, tanS).xy, zexp, szS);
    if (c.a > 0) zOut = z;
    return c;
}
[numthreads(8, 8, 1)] void resolve_d(uint3 t : SV_DispatchThreadID) {
    if (any(t.xy >= (uint2)SzO.xy)) return;
    int2 q = int2(t.xy); float z;
    float4 c = Resolve(q, OtoD, TanD, SzD, z);
    Nxt[q] = float4(c.rgb, c.a > 0 ? 1.0 : 0.0);
    OutD[q] = z;
}
[numthreads(8, 8, 1)] void resolve_h(uint3 t : SV_DispatchThreadID) {
    if (any(t.xy >= (uint2)SzO.xy)) return;
    int2 q = int2(t.xy);
    float4 cur = Cur.Load(int3(q, 0));
    if (cur.a > 0.5) { Nxt[q] = cur; return; }
    float z;
    float4 c = Resolve(q, OtoH, TanH, SzH, z);
    if (c.a > 0) { Nxt[q] = float4(c.rgb, 2.0); OutD[q] = z; }
    else Nxt[q] = cur;
}

// ---- slot 4: fill from the background side of the gap (the farther real pixel), skipping its soft edge pixels
bool Side(int2 q, int2 step, out float3 col, out float z) {
    col = 0; z = -1;
    int R = (int)Opt.x;
    [loop] for (int i = 1; i <= R; i++) {
        int2 p = q + step * i;
        if (p.x < 0 || p.y < 0 || p.x >= (int)SzO.x || p.y >= (int)SzO.y) return false;
        float4 s = Cur.Load(int3(p, 0));
        if (s.a > 0.5) {
            z = CurD.Load(int3(p, 0));
            int2 p2 = clamp(p + step * 2, int2(0, 0), int2(SzO.xy) - 1);
            float4 s2 = Cur.Load(int3(p2, 0));
            col = (s2.a > 0.5 && Near(CurD.Load(int3(p2, 0)), z, 0.05)) ? s2.rgb : s.rgb;
            return true;
        }
    }
    return false;
}
[numthreads(8, 8, 1)] void fill_bg(uint3 t : SV_DispatchThreadID) {
    if (any(t.xy >= (uint2)SzO.xy)) return;
    int2 q = int2(t.xy);
    float4 c = Cur.Load(int3(q, 0));
    if (c.a > 0.5) { Nxt[q] = c; return; }
    float3 ca, cb; float za, zb;
    bool a = Side(q, int2(-1, 0), ca, za), b = Side(q, int2(1, 0), cb, zb);
    if (!a && !b) { a = Side(q, int2(0, -1), ca, za); b = Side(q, int2(0, 1), cb, zb); }
    float3 o = 0;
    if (a && b) o = Near(za, zb, 0.05) ? (ca + cb) * 0.5 : (za > zb ? ca : cb);
    else if (a) o = ca;
    else if (b) o = cb;
    Nxt[q] = float4(o, (a || b) ? 3.0 : 0.0);
}

// ---- slot 5: soften the filled pixels (streaks) using filled neighbours only - real foreground never bleeds in
[numthreads(8, 8, 1)] void seam_soft(uint3 t : SV_DispatchThreadID) {
    if (any(t.xy >= (uint2)SzO.xy)) return;
    int2 q = int2(t.xy);
    float4 c = Cur.Load(int3(q, 0));
    if (c.a < 2.5) { Nxt[q] = c; return; }
    float3 acc = 0; float n = 0;
    [unroll] for (int y = -2; y <= 2; y++) [unroll] for (int x = -2; x <= 2; x++) {
        int2 p = clamp(q + int2(x, y), int2(0, 0), int2(SzO.xy) - 1);
        float4 s = Cur.Load(int3(p, 0));
        if (s.a > 2.5) { acc += s.rgb; n += 1; }
    }
    Nxt[q] = float4(acc / max(n, 1.0), c.a);
}

// ---- slot 8: light contrast-adaptive sharpen
[numthreads(8, 8, 1)] void sharpen(uint3 t : SV_DispatchThreadID) {
    if (any(t.xy >= (uint2)SzO.xy)) return;
    int2 q = int2(t.xy), m = int2(SzO.xy) - 1;
    float4 c = Cur.Load(int3(q, 0));
    float3 a = Cur.Load(int3(clamp(q + int2(-1, 0), 0, m), 0)).rgb, b = Cur.Load(int3(clamp(q + int2(1, 0), 0, m), 0)).rgb;
    float3 u = Cur.Load(int3(clamp(q + int2(0, -1), 0, m), 0)).rgb, d = Cur.Load(int3(clamp(q + int2(0, 1), 0, m), 0)).rgb;
    float3 mn = min(c.rgb, min(min(a, b), min(u, d))), mx = max(c.rgb, max(max(a, b), max(u, d)));
    Nxt[q] = float4(clamp(c.rgb + Opt.z * (c.rgb - (a + b + u + d) * 0.25), mn, mx), c.a);
}
)HLSL";

struct Cb {
    float DtoO[16], OtoD[16], HtoO[16], OtoH[16];
    float TanD[4], TanO[4], TanH[4];
    float SzD[4], SzO[4], SzH[4];
    float Fmt[4], Opt[4];
};
static_assert(sizeof(Cb) % 16 == 0, "cbuffer size");

// ---- small rigid-transform math (row-major, column vectors: p' = M p)
struct M4 { float m[4][4]; };
M4 pose_to_world(const EyeView& v) {
    const float x = v.quat[0], y = v.quat[1], z = v.quat[2], w = v.quat[3];
    M4 r{};
    r.m[0][0] = 1 - 2 * (y * y + z * z); r.m[0][1] = 2 * (x * y - z * w);     r.m[0][2] = 2 * (x * z + y * w);
    r.m[1][0] = 2 * (x * y + z * w);     r.m[1][1] = 1 - 2 * (x * x + z * z); r.m[1][2] = 2 * (y * z - x * w);
    r.m[2][0] = 2 * (x * z - y * w);     r.m[2][1] = 2 * (y * z + x * w);     r.m[2][2] = 1 - 2 * (x * x + y * y);
    r.m[0][3] = v.pos[0]; r.m[1][3] = v.pos[1]; r.m[2][3] = v.pos[2]; r.m[3][3] = 1;
    return r;
}
M4 rigid_inverse(const M4& a) {
    M4 r{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r.m[i][j] = a.m[j][i];
    for (int i = 0; i < 3; ++i) r.m[i][3] = -(r.m[i][0] * a.m[0][3] + r.m[i][1] * a.m[1][3] + r.m[i][2] * a.m[2][3]);
    r.m[3][3] = 1;
    return r;
}
M4 mul(const M4& a, const M4& b) {
    M4 r{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k) r.m[i][j] += a.m[i][k] * b.m[k][j];
    return r;
}
void put(float dst[16], const M4& a) { std::memcpy(dst, a.m, sizeof(a.m)); }
void put4(float dst[4], float a, float b, float c, float d) { dst[0] = a; dst[1] = b; dst[2] = c; dst[3] = d; }

template <class T> void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }

struct Tex {
    ID3D11Texture2D* t = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    ID3D11UnorderedAccessView* uav = nullptr;
    UINT w = 0, h = 0;
    DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN;
    void release() { rel(uav); rel(srv); rel(t); w = h = 0; }
    bool ensure(ID3D11Device* d, UINT nw, UINT nh, DXGI_FORMAT nf, bool srvToo) {
        if (t && w == nw && h == nh && f == nf) return true;
        release();
        D3D11_TEXTURE2D_DESC td{};
        td.Width = nw; td.Height = nh; td.MipLevels = 1; td.ArraySize = 1; td.Format = nf;
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | (srvToo ? D3D11_BIND_SHADER_RESOURCE : 0);
        if (FAILED(d->CreateTexture2D(&td, nullptr, &t))) return false;
        if (FAILED(d->CreateUnorderedAccessView(t, nullptr, &uav))) return false;
        if (srvToo && FAILED(d->CreateShaderResourceView(t, nullptr, &srv))) return false;
        w = nw; h = nh; f = nf;
        return true;
    }
};

enum Shader { kSDepthD, kSDepthH, kSSplatD, kSSplatH, kSResolveD, kSResolveH, kSFill, kSSeam, kSSharpen, kShaders };
const char* kEntry[kShaders] = {"depth_d", "depth_h", "splat_d", "splat_h", "resolve_d", "resolve_h", "fill_bg", "seam_soft", "sharpen"};

const char* kSlotNames[kSlots] = {"depth", "move", "real", "fill", "seam", "steady", "hud", "sharpen"};

}  // namespace

const char* slot_name(int slot) { return slot >= 0 && slot < kSlots ? kSlotNames[slot] : "?"; }

struct Pipeline::Impl {
    Pipeline* owner = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11ComputeShader* cs[kShaders]{};
    ID3D11Buffer* cb = nullptr;
    Tex dM, hM, key, outD, pic[2];
    int cur = 0;   // pic[cur] = the picture so far
    ID3D11DeviceContext* c = nullptr;
    const Inputs* in = nullptr;
    bool haveHistory = false;

    struct Method { const char* name; void (*run)(Impl&); };
    std::vector<Method> methods[kSlots];
    int chosen[kSlots]{};

    // ---- dispatch helpers: every dispatch binds what it needs and unbinds everything after
    void go(Shader s, UINT w, UINT h, ID3D11ShaderResourceView* const srv[5], ID3D11UnorderedAccessView* const uav[4]) {
        c->CSSetShader(cs[s], nullptr, 0);
        c->CSSetConstantBuffers(0, 1, &cb);
        c->CSSetShaderResources(0, 5, srv);
        c->CSSetUnorderedAccessViews(0, 4, uav, nullptr);
        c->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
        ID3D11ShaderResourceView* ns[5]{};
        ID3D11UnorderedAccessView* nu[4]{};
        c->CSSetShaderResources(0, 5, ns);
        c->CSSetUnorderedAccessViews(0, 4, nu, nullptr);
    }
    void step(Shader s) {   // picture pass: Cur = pic[cur] -> Nxt = pic[cur ^ 1], then flip
        ID3D11ShaderResourceView* srv[5] = {nullptr, nullptr, nullptr, pic[cur].srv, outD.srv};
        ID3D11UnorderedAccessView* uav[4] = {nullptr, nullptr, pic[cur ^ 1].uav, nullptr};
        go(s, pic[0].w, pic[0].h, srv, uav);
        cur ^= 1;
    }
    void splat_resolve(Shader splat, Shader resolve, ID3D11ShaderResourceView* srcD, ID3D11ShaderResourceView* srcC,
                       UINT sw, UINT sh) {
        const UINT none[4] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
        c->ClearUnorderedAccessViewUint(key.uav, none);
        {
            ID3D11ShaderResourceView* srv[5] = {nullptr, srcD, nullptr, nullptr, nullptr};
            ID3D11UnorderedAccessView* uav[4] = {nullptr, key.uav, nullptr, nullptr};
            go(splat, sw, sh, srv, uav);
        }
        {
            ID3D11ShaderResourceView* srv[5] = {nullptr, srcD, srcC, pic[cur].srv, nullptr};
            ID3D11UnorderedAccessView* uav[4] = {nullptr, key.uav, pic[cur ^ 1].uav, outD.uav};
            go(resolve, pic[0].w, pic[0].h, srv, uav);
            cur ^= 1;
        }
    }

    // ---- the methods
    static void depth_given(Impl& s) {
        ID3D11ShaderResourceView* srv[5] = {s.in->drawn.depth, nullptr, nullptr, nullptr, nullptr};
        ID3D11UnorderedAccessView* uav[4] = {s.dM.uav, nullptr, nullptr, nullptr};
        s.go(kSDepthD, s.in->drawn.w, s.in->drawn.h, srv, uav);
        if (s.haveHistory) {
            srv[0] = s.in->history.depth; uav[0] = s.hM.uav;
            s.go(kSDepthH, s.in->history.w, s.in->history.h, srv, uav);
        }
    }
    static void move_splat(Impl& s) {
        const float zero[4] = {0, 0, 0, 0};
        s.c->ClearUnorderedAccessViewFloat(s.outD.uav, zero);
        s.splat_resolve(kSSplatD, kSResolveD, s.dM.srv, s.in->drawn.colour, s.in->drawn.w, s.in->drawn.h);
    }
    static void real_history(Impl& s) {
        if (s.haveHistory) s.splat_resolve(kSSplatH, kSResolveH, s.hM.srv, s.in->history.colour, s.in->history.w, s.in->history.h);
    }
    static void fill_background(Impl& s) { s.step(kSFill); }
    static void seam_soften(Impl& s) { s.step(kSSeam); }
    static void sharpen_light(Impl& s) { s.step(kSSharpen); }
    static void nothing(Impl&) {}

    void register_methods() {
        methods[kDepth] = {{"given", depth_given}};
        methods[kMove] = {{"splat", move_splat}};
        methods[kReal] = {{"off", nothing}, {"history", real_history}};
        methods[kFill] = {{"off", nothing}, {"background", fill_background}};
        methods[kSeam] = {{"off", nothing}, {"soften", seam_soften}};
        methods[kSteady] = {{"off", nothing}};
        methods[kHud] = {{"layer", nothing}};   // the HUD is never in the input; the core shows it as its own layer
        methods[kSharpen] = {{"off", nothing}, {"light", sharpen_light}};
        defaults();
    }
    void defaults() {
        for (int& i : chosen) i = 0;
        chosen[kReal] = 1; chosen[kFill] = 1; chosen[kSeam] = 1;
    }
};

Pipeline::Pipeline() : m_(new Impl) { m_->owner = this; m_->register_methods(); }
Pipeline::~Pipeline() { destroy(); delete m_; }

bool Pipeline::create(ID3D11Device* device, std::string* error) {
    destroy();
    m_->dev = device;
    m_->dev->AddRef();
    for (int i = 0; i < kShaders; ++i) {
        ID3DBlob* code = nullptr;
        ID3DBlob* err = nullptr;
        const HRESULT hr = D3DCompile(kHlsl, sizeof(kHlsl) - 1, "vrcore_rebuild", nullptr, nullptr, kEntry[i], "cs_5_0",
                                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
        if (FAILED(hr) || FAILED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &m_->cs[i]))) {
            if (error) {
                *error = std::string("rebuild shader ") + kEntry[i] + ": ";
                if (err) error->append(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize());
            }
            rel(code); rel(err);
            destroy();
            return false;
        }
        rel(code); rel(err);
    }
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(Cb); bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device->CreateBuffer(&bd, nullptr, &m_->cb))) {
        if (error) *error = "rebuild constant buffer";
        destroy();
        return false;
    }
    return true;
}

void Pipeline::destroy() {
    if (!m_) return;
    for (auto*& s : m_->cs) rel(s);
    rel(m_->cb);
    m_->dM.release(); m_->hM.release(); m_->key.release(); m_->outD.release();
    m_->pic[0].release(); m_->pic[1].release();
    rel(m_->dev);
}

ID3D11Texture2D* Pipeline::output_texture() const { return m_->pic[m_->cur].t; }

ID3D11ShaderResourceView* Pipeline::run(ID3D11DeviceContext* c, const Inputs& in) {
    Impl& s = *m_;
    if (!s.dev || !s.cb || !c || !in.drawn.colour || !in.drawn.depth || !in.drawn.w || !in.drawn.h) return nullptr;
    const UINT ow = in.out_w ? in.out_w : in.drawn.w, oh = in.out_h ? in.out_h : in.drawn.h;
    s.haveHistory = in.history.colour && in.history.depth && in.history.w && in.history.h;
    if (!s.dM.ensure(s.dev, in.drawn.w, in.drawn.h, DXGI_FORMAT_R32_FLOAT, true) ||
        (s.haveHistory && !s.hM.ensure(s.dev, in.history.w, in.history.h, DXGI_FORMAT_R32_FLOAT, true)) ||
        !s.key.ensure(s.dev, ow, oh, DXGI_FORMAT_R32_UINT, false) ||
        !s.outD.ensure(s.dev, ow, oh, DXGI_FORMAT_R32_FLOAT, true) ||
        !s.pic[0].ensure(s.dev, ow, oh, DXGI_FORMAT_R16G16B16A16_FLOAT, true) ||
        !s.pic[1].ensure(s.dev, ow, oh, DXGI_FORMAT_R16G16B16A16_FLOAT, true))
        return nullptr;

    Cb k{};
    const M4 wD = pose_to_world(in.drawn.view), wO = pose_to_world(in.other);
    const M4 oInv = rigid_inverse(wO);
    put(k.DtoO, mul(oInv, wD));
    put(k.OtoD, mul(rigid_inverse(wD), wO));
    if (s.haveHistory) {
        const M4 wH = pose_to_world(in.history.view);
        put(k.HtoO, mul(oInv, wH));
        put(k.OtoH, mul(rigid_inverse(wH), wO));
        std::memcpy(k.TanH, in.history.view.tan, sizeof(k.TanH));
        put4(k.SzH, float(in.history.w), float(in.history.h), 1.0f / in.history.w, 1.0f / in.history.h);
    }
    std::memcpy(k.TanD, in.drawn.view.tan, sizeof(k.TanD));
    std::memcpy(k.TanO, in.other.tan, sizeof(k.TanO));
    put4(k.SzD, float(in.drawn.w), float(in.drawn.h), 1.0f / in.drawn.w, 1.0f / in.drawn.h);
    put4(k.SzO, float(ow), float(oh), 1.0f / ow, 1.0f / oh);
    put4(k.Fmt, float(static_cast<int>(in.depth_kind)), in.near_z, in.far_z, in.units_to_m);
    put4(k.Opt, reach_px > 0 ? reach_px : float(ow) / 8.0f, edge_tol, sharpen, in.sky_m);
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(c->Map(s.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) return nullptr;
    std::memcpy(map.pData, &k, sizeof(k));
    c->Unmap(s.cb, 0);

    s.c = c; s.in = &in; s.cur = 0;
    for (int slot = 0; slot < kSlots; ++slot) s.methods[slot][s.chosen[slot]].run(s);
    c->CSSetShader(nullptr, nullptr, 0);
    s.c = nullptr; s.in = nullptr;
    return s.pic[s.cur].srv;
}

bool Pipeline::select(int slot, const char* method) {
    if (slot < 0 || slot >= kSlots || !method) return false;
    for (size_t i = 0; i < m_->methods[slot].size(); ++i)
        if (std::strcmp(m_->methods[slot][i].name, method) == 0) { m_->chosen[slot] = static_cast<int>(i); return true; }
    return false;
}
const char* Pipeline::selected(int slot) const {
    return slot >= 0 && slot < kSlots ? m_->methods[slot][m_->chosen[slot]].name : "?";
}
std::string Pipeline::list() const {
    std::string s = "rebuild:";
    for (int slot = 0; slot < kSlots; ++slot) {
        s += " ";
        s += std::to_string(slot + 1) + "." + kSlotNames[slot] + "=";
        for (size_t i = 0; i < m_->methods[slot].size(); ++i) {
            if (i) s += "|";
            const bool on = static_cast<int>(i) == m_->chosen[slot];
            if (on) s += "[";
            s += m_->methods[slot][i].name;
            if (on) s += "]";
        }
    }
    char opt[128];
    std::snprintf(opt, sizeof(opt), "  reach %.0f px (0 = 1/8 width), tol %.3f, sharp %.2f", reach_px, edge_tol, sharpen);
    return s + opt;
}
std::string Pipeline::command(const char* text) {
    char a[32]{}, b[32]{};
    const int n = text ? std::sscanf(text, "%31s %31s", a, b) : 0;
    if (n < 1 || std::strcmp(a, "list") == 0) return list();
    if (std::strcmp(a, "default") == 0) { m_->defaults(); return list(); }
    if (n == 2 && std::strcmp(a, "reach") == 0) { reach_px = static_cast<float>(std::atof(b)); return list(); }
    if (n == 2 && std::strcmp(a, "tol") == 0) { edge_tol = static_cast<float>(std::atof(b)); return list(); }
    if (n == 2 && std::strcmp(a, "sharp") == 0) { sharpen = static_cast<float>(std::atof(b)); return list(); }
    for (int slot = 0; slot < kSlots; ++slot)
        if (n == 2 && std::strcmp(a, kSlotNames[slot]) == 0)
            return select(slot, b) ? list() : std::string("rebuild: slot ") + a + " has no method " + b + " - " + list();
    return std::string("rebuild: unknown '") + text + "' - " + list();
}

}  // namespace bvr::rebuild
