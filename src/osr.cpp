// Port of ac6vr/src/eye_osr.cpp to a DirectX 11 game. The eye is laid on an even canvas (the library wants the view centred) by DirectX 11 compute, the library runs on its own
// DirectX 12 device on the same card, its answer is cut out of the canvas again. One fence orders both devices; nothing waits on the processor.
#include "compute_keep.hpp"
#include "osr.hpp"
#include "paths.hpp"
#include "core/util/log.h"
#include "../third_party/osr/abi.h"
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
namespace mod::osr {
float motionSign = 1; int objectMotion = 50, saveCams = 0;
namespace {
template <class T> using Ptr = Microsoft::WRL::ComPtr<T>;
std::atomic<int> g_state{0}; char g_line[260] = "not used";
decltype(&ofxr_osr_v1) g_eval = nullptr;
Ptr<ID3D12Device> d12; Ptr<ID3D12CommandQueue> q12; Ptr<ID3D12Fence> f12; Ptr<ID3D11Fence> f11; Ptr<ID3D11Device5> d11; uint64_t g_value = 0;
Ptr<ID3D11ComputeShader> csColour, csGuide; Ptr<ID3D11Buffer> cb; Ptr<ID3DDeviceContextState> own;
constexpr int kRing = 4;
struct Shared { Ptr<ID3D11Texture2D> t11; Ptr<ID3D12Resource> t12; Ptr<ID3D11UnorderedAccessView> uav; Ptr<ID3D11ShaderResourceView> srv; UINT w = 0, h = 0; };
struct Slot { Shared colour, depth, motion; Ptr<ID3D12CommandAllocator> alloc; Ptr<ID3D12GraphicsCommandList> list; uint64_t done = 0; } g_slot[kRing]; int g_at = 0;
Shared g_out; EyeCam g_was[2]; bool g_have[2]{}; int g_lastEye = -1; uint64_t g_seq = 0; bool g_restart = true; uint32_t n_made = 0, n_warm = 0, n_err = 0, g_status = 0;
const char kHlsl[] = R"(
Texture2D<float4> A : register(t0); Texture2D<float2> M : register(t1); RWTexture2D<unorm float4> oColour : register(u0); RWTexture2D<float> oDepth : register(u0); RWTexture2D<float2> oMotion : register(u1);
cbuffer C : register(b0) { int2 Size, Offset; int2 Canvas; float2 PZ; float2 Tan, Object; float4 Same[3], Other[3]; float2 Nudge, Unused; };
[numthreads(8,8,1)] void colour(uint3 id : SV_DispatchThreadID) { if (any((int2)id.xy >= Canvas)) return; oColour[id.xy] = float4(A.Load(int3(clamp((int2)id.xy - Offset, 0, Size - 1), 0)).rgb, 1); }
float2 seen(float4 R[3], float4 h) { float3 c = float3(dot(R[0], h), dot(R[1], h), dot(R[2], h)); return c.xy / max(c.z, 1e-5); }
[numthreads(8,8,1)] void guide(uint3 id : SV_DispatchThreadID) {
  if (any((int2)id.xy >= Canvas)) return;
  int2 p = (int2)id.xy - Offset, q = clamp(p, 0, Size - 1); float d = A.Load(int3(q, 0)).r;
  oDepth[id.xy] = any(p != q) ? -1 : 1 - d;                                      // outside this eye's own picture: nothing was seen there
  float w = PZ.y / min(d - PZ.x, -1e-7);                                     // standard lens: d = PZ.x + PZ.y / w
  float2 t = ((id.xy + .5) / Canvas * float2(2, -2) + float2(-1, 1)) * Tan; float4 h = float4(t * w, w, 1); float2 perTan = Canvas / (2 * Tan) * float2(1, -1);
  float2 same = (seen(Same, h) - t) * perTan, other = (seen(Other, h) - t) * perTan;   // where the point was, in pixels from here
  float2 own = M.Load(int3(q, 0)) * Size * Object.y + Nudge - same; float2 was = p + .5 + same; if (any(p != q) || any(was < 1) || any(was > Size - 1) || dot(own, own) < .0025) own = 0;   // the game cuts movement off at the picture's edge
    // what is left moved by itself
  oMotion[id.xy] = clamp(other + own * Object.x, -30000, 30000);
})";
struct Constants { int size[2], offset[2], canvas[2]; float pz[2], tan[2], object[2]; float same[12], other[12]; float nudge[2], unused[2]; };
static_assert(sizeof(Constants) == 160);
bool boot(ID3D11Device* dev) {
    HMODULE self{}; GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&boot), &self);
    wchar_t p[MAX_PATH]{}; GetModuleFileNameW(self, p, MAX_PATH); if (wchar_t* e = wcsrchr(p, L'\\')) wcscpy_s(e, MAX_PATH - (e - p), L"\\legoswvr\\ofxr_osr.dll");
    const HMODULE m = LoadLibraryW(p); if (m) g_eval = reinterpret_cast<decltype(g_eval)>(GetProcAddress(m, "ofxr_osr_v1"));
    if (!g_eval) { snprintf(g_line, sizeof g_line, "ofxr_osr.dll is missing"); return false; }
    Ptr<IDXGIDevice> xd; Ptr<IDXGIAdapter> ad; const HMODULE l12 = LoadLibraryW(L"d3d12.dll"); auto make = l12 ? reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(l12, "D3D12CreateDevice")) : nullptr;
    if (!make || FAILED(dev->QueryInterface(IID_PPV_ARGS(&xd))) || FAILED(xd->GetAdapter(&ad)) || FAILED(make(ad.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d12))) || FAILED(dev->QueryInterface(IID_PPV_ARGS(&d11)))) return false;
    const D3D12_COMMAND_QUEUE_DESC qd{D3D12_COMMAND_LIST_TYPE_DIRECT}; if (FAILED(d12->CreateCommandQueue(&qd, IID_PPV_ARGS(&q12)))) return false;
    HANDLE h = nullptr; if (FAILED(d12->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&f12))) || FAILED(d12->CreateSharedHandle(f12.Get(), nullptr, GENERIC_ALL, nullptr, &h))) return false;
    const HRESULT hf = d11->OpenSharedFence(h, IID_PPV_ARGS(&f11)); CloseHandle(h); if (FAILED(hf)) return false;
    for (auto& [name, cs] : {std::pair<const char*, Ptr<ID3D11ComputeShader>&>{"colour", csColour}, {"guide", csGuide}}) {
        Ptr<ID3DBlob> b, e; if (FAILED(D3DCompile(kHlsl, sizeof kHlsl - 1, "osr", nullptr, nullptr, name, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e))) { BVR_LOG("[osr] shader %s: %s", name, e ? static_cast<const char*>(e->GetBufferPointer()) : "?"); return false; }
        if (FAILED(dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &cs))) return false;
    }
    const D3D11_BUFFER_DESC bd{sizeof(Constants), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER}; if (FAILED(dev->CreateBuffer(&bd, nullptr, &cb))) return false;
    D3D_FEATURE_LEVEL fl = dev->GetFeatureLevel(), got; if (FAILED(d11->CreateDeviceContextState(0, &fl, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1), &got, &own))) return false;
    for (auto& s : g_slot) if (FAILED(d12->CreateCommandAllocator(qd.Type, IID_PPV_ARGS(&s.alloc))) || FAILED(d12->CreateCommandList(0, qd.Type, s.alloc.Get(), nullptr, IID_PPV_ARGS(&s.list))) || FAILED(s.list->Close())) return false;
    return true;
}
bool shared(Shared& s, UINT w, UINT h, DXGI_FORMAT f) {
    if (s.t11 && s.w == w && s.h == h) return true; s = Shared{}; s.w = w; s.h = h;
    const D3D11_TEXTURE2D_DESC d{w, h, 1, 1, f, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE};
    Ptr<IDXGIResource1> r; HANDLE n = nullptr; if (FAILED(d11->CreateTexture2D(&d, nullptr, &s.t11)) || FAILED(s.t11.As(&r)) || FAILED(r->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &n))) { s = Shared{}; return false; }
    const HRESULT o = d12->OpenSharedHandle(n, IID_PPV_ARGS(&s.t12)); CloseHandle(n);
    if (FAILED(o) || FAILED(d11->CreateUnorderedAccessView(s.t11.Get(), nullptr, &s.uav)) || FAILED(d11->CreateShaderResourceView(s.t11.Get(), nullptr, &s.srv))) { s = Shared{}; return false; } return true;
}
void wait_card() { if (f12->GetCompletedValue() < g_value) if (HANDLE e = CreateEventW(nullptr, FALSE, FALSE, nullptr)) { f12->SetEventOnCompletion(g_value, e); WaitForSingleObject(e, 1000); CloseHandle(e); } }
// rows: a point in this eye's view -> the same point in another view (row vectors, rigid)
void between(const float* V, const float* U, float rows[12]) {
    for (int k = 0; k < 4; ++k) { double v[4]{}; v[k] = 1; double w[3]{}; for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) w[i] += (v[j] - double(V[12 + j]) * v[3]) * V[i * 4 + j];
        for (int j = 0; j < 3; ++j) { double e = double(U[12 + j]) * v[3]; for (int i = 0; i < 3; ++i) e += w[i] * U[i * 4 + j]; rows[j * 4 + k] = float(e); } }
}
void lens(const float* P, double t[4]) { t[0] = (-1 - P[8]) / P[0]; t[1] = (1 - P[8]) / P[0]; t[2] = (1 - P[9]) / P[5]; t[3] = (-1 - P[9]) / P[5]; }
}  // namespace
bool ready(ID3D11Device* dev) { int z = 0; if (dev && g_state.compare_exchange_strong(z, 1)) { snprintf(g_line, sizeof g_line, "starting"); std::thread([dev] { const bool ok = boot(dev); if (ok) snprintf(g_line, sizeof g_line, "ready"); BVR_LOG("[osr] %s", ok ? "ready" : "NOT available"); g_state = ok ? 2 : 3; }).detach(); } return g_state == 2; }
void forget() { g_have[0] = g_have[1] = false; g_lastEye = -1; g_restart = true; }
ID3D11ShaderResourceView* run(ID3D11DeviceContext* ctx, int eye, ID3D11Texture2D* colour, ID3D11Texture2D* depth, ID3D11Texture2D* motion, const EyeCam cam[2], float ms) {
    if (g_state != 2 || !colour || !depth || !motion) return nullptr;
    const int o = eye ^ 1; D3D11_TEXTURE2D_DESC cd, dd; colour->GetDesc(&cd); depth->GetDesc(&dd); double a[4], b[4]; lens(cam[eye].projPlain, a); lens(cam[o].projPlain, b);
    const double tx = std::max({-a[0], a[1], -b[0], b[1]}), ty = std::max({a[2], -a[3], b[2], -b[3]});       // one even canvas that holds both eyes' views
    auto lay = [&](UINT w, UINT h, const double* t, int size[2], int off[2], int can[2]) {
        const double kx = w / (t[1] - t[0]), ky = h / (t[2] - t[3]); size[0] = int(w); size[1] = int(h); can[0] = std::max(int(w), int(std::lround(2 * tx * kx))); can[1] = std::max(int(h), int(std::lround(2 * ty * ky)));
        off[0] = std::clamp(int(std::lround((tx + t[0]) * kx)), 0, can[0] - size[0]); off[1] = std::clamp(int(std::lround((ty - t[2]) * ky)), 0, can[1] - size[1]); };
    Constants c{}, g{}, back{}; lay(cd.Width, cd.Height, a, c.size, c.offset, c.canvas); lay(dd.Width, dd.Height, a, g.size, g.offset, g.canvas); lay(cd.Width, cd.Height, b, back.size, back.offset, back.canvas);
    Slot& s = g_slot[g_at]; if (f12->GetCompletedValue() < s.done) { ++n_err; return nullptr; }
    if (!s.colour.t11 || s.colour.w != UINT(c.canvas[0]) || s.colour.h != UINT(c.canvas[1]) || s.depth.w != UINT(g.canvas[0]) || s.depth.h != UINT(g.canvas[1]) || g_out.w != cd.Width || g_out.h != cd.Height) wait_card();
    if (!shared(s.colour, c.canvas[0], c.canvas[1], DXGI_FORMAT_R8G8B8A8_UNORM) || !shared(s.depth, g.canvas[0], g.canvas[1], DXGI_FORMAT_R32_FLOAT) || !shared(s.motion, g.canvas[0], g.canvas[1], DXGI_FORMAT_R16G16_FLOAT) || !shared(g_out, cd.Width, cd.Height, DXGI_FORMAT_R8G8B8A8_UNORM)) { ++n_err; return nullptr; }
    const bool follows = g_lastEye == o && g_have[0] && g_have[1]; const float* P = cam[eye].projPlain;
    g.pz[0] = P[10]; g.pz[1] = P[14]; g.tan[0] = float(tx); g.tan[1] = float(ty); g.object[0] = follows ? objectMotion * .01f : 0; g.object[1] = motionSign; g.nudge[0] = cam[eye].jx; g.nudge[1] = cam[eye].jy;   // the game's movement carries this picture's sub-pixel nudge
    between(cam[eye].view, follows ? g_was[eye].view : cam[eye].view, g.same); between(cam[eye].view, follows ? g_was[o].view : cam[eye].view, g.other);
    if (saveCams > 0) { --saveCams; wchar_t f[300]; swprintf_s(f, L"%s\\cams%d_0x0.bin", bvr::log::data_dir(), eye); if (FILE* w = _wfopen(f, L"wb")) { fwrite(cam, sizeof(EyeCam), 2, w); fwrite(g_was, sizeof(EyeCam), 2, w); const int k = follows; fwrite(&k, 4, 1, w); fclose(w); } }
    Ptr<ID3D11DeviceContext4> c4; if (FAILED(ctx->QueryInterface(IID_PPV_ARGS(&c4)))) return nullptr;
    {   // only the compute stage is used here
        ComputeKeep keep(c4.Get());
        Ptr<ID3D11ShaderResourceView> vc, vd, vm; D3D11_SHADER_RESOURCE_VIEW_DESC v{}; v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; v.Texture2D.MipLevels = 1;
        v.Format = cd.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ? DXGI_FORMAT_R8G8B8A8_UNORM : cd.Format; d11->CreateShaderResourceView(colour, &v, &vc);
        v.Format = dd.Format == DXGI_FORMAT_R32G8X24_TYPELESS ? DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS : DXGI_FORMAT_R32_FLOAT; d11->CreateShaderResourceView(depth, &v, &vd); v.Format = DXGI_FORMAT_R16G16_SNORM; d11->CreateShaderResourceView(motion, &v, &vm);
        ID3D11ShaderResourceView *s1[2] = {vc.Get(), nullptr}, *s2[2] = {vd.Get(), vm.Get()}, *no[2]{}; ID3D11UnorderedAccessView *u1[2] = {s.colour.uav.Get(), nullptr}, *u2[2] = {s.depth.uav.Get(), s.motion.uav.Get()}, *nu[2]{}; ID3D11Buffer* k = cb.Get();
        ctx->CSSetConstantBuffers(0, 1, &k); ctx->UpdateSubresource(cb.Get(), 0, nullptr, &c, 0, 0); ctx->CSSetShader(csColour.Get(), nullptr, 0); ctx->CSSetShaderResources(0, 2, s1); ctx->CSSetUnorderedAccessViews(0, 2, u1, nullptr); ctx->Dispatch((c.canvas[0] + 7) / 8, (c.canvas[1] + 7) / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 2, nu, nullptr); ctx->UpdateSubresource(cb.Get(), 0, nullptr, &g, 0, 0); ctx->CSSetShader(csGuide.Get(), nullptr, 0); ctx->CSSetShaderResources(0, 2, s2); ctx->CSSetUnorderedAccessViews(0, 2, u2, nullptr); ctx->Dispatch((g.canvas[0] + 7) / 8, (g.canvas[1] + 7) / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 2, nu, nullptr); ctx->CSSetShaderResources(0, 2, no);
    }
    c4->Signal(f11.Get(), ++g_value); ctx->Flush(); q12->Wait(f12.Get(), g_value);
    LarpFrame fr{}; fr.size = sizeof fr; fr.eye = uint32_t(eye); if (!follows || g_restart) ++g_seq; g_restart = false; fr.seq = ++g_seq; fr.device = d12.Get(); fr.queue = q12.Get(); fr.color = s.colour.t12.Get(); fr.depth = s.depth.t12.Get(); fr.motion = s.motion.t12.Get();
    fr.render[0] = g.canvas[0]; fr.render[1] = g.canvas[1]; fr.scale[0] = fr.scale[1] = 1; fr.near_z = cam[eye].nearZ; fr.far_z = cam[eye].farZ; fr.fov_rad = float(2 * std::atan(ty)); fr.aspect = float(tx / ty); fr.frame_ms = ms; fr.inverted = 1;   // depth handed over turned round (near = 1): with near = 0 the library's movement step reads it the wrong way and moves still walls by hundreds of pixels
   
    double apart = 0; const float *V = cam[eye].view, *O = cam[o].view;
    for (int i = 0; i < 3; ++i) { const double m = i == 2 ? -1 : 1;      // the game is left-handed, the library right-handed: z turned round
        fr.camera[i] = float(m * V[i * 4]); fr.camera[4 + i] = float(m * V[i * 4 + 1]); fr.camera[8 + i] = float(-m * V[i * 4 + 2]); double x = 0, y = 0; for (int j = 0; j < 3; ++j) { x -= double(V[12 + j]) * V[i * 4 + j]; y -= double(O[12 + j]) * O[i * 4 + j]; } fr.camera[12 + i] = float(m * x); apart += (x - y) * (x - y); }
    fr.camera[15] = 1; fr.baseline = float(std::sqrt(apart)); fr.ipd_metres = std::clamp(fr.baseline, .05f, .08f);
    LarpReceipt rc{}; rc.size = sizeof rc; const int got = g_eval(&fr, &rc); g_was[eye] = cam[eye]; g_have[eye] = true; g_lastEye = eye; ID3D11ShaderResourceView* ret = nullptr;
    if (got == 1 && rc.output && SUCCEEDED(s.alloc->Reset()) && SUCCEEDED(s.list->Reset(s.alloc.Get(), nullptr))) {
        auto bar = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES x, D3D12_RESOURCE_STATES y) { D3D12_RESOURCE_BARRIER z{}; z.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; z.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, x, y}; s.list->ResourceBarrier(1, &z); };
        bar(rc.output, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE); bar(g_out.t12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION to{}, from{}; to.pResource = g_out.t12.Get(); from.pResource = rc.output; const D3D12_BOX box{UINT(back.offset[0]), UINT(back.offset[1]), 0, UINT(back.offset[0] + back.size[0]), UINT(back.offset[1] + back.size[1]), 1};
        s.list->CopyTextureRegion(&to, 0, 0, 0, &from, &box); bar(rc.output, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE); bar(g_out.t12.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
        if (SUCCEEDED(s.list->Close())) { ID3D12CommandList* go[] = {s.list.Get()}; q12->ExecuteCommandLists(1, go); ret = g_out.srv.Get(); ++n_made; } else ++n_err;
    } else if (got == 0) ++n_warm; else { ++n_err; g_status = rc.status; g_restart = true; }
    s.done = ++g_value; q12->Signal(f12.Get(), g_value); c4->Wait(f11.Get(), g_value); g_at = (g_at + 1) % kRing;
    snprintf(g_line, sizeof g_line, "made %u, warming up %u, errors %u (stage %u)", n_made, n_warm, n_err, g_status); return ret;
}
const char* line() { return g_line; }
}
