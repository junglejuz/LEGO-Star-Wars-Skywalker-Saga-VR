// NVIDIA DLSS super resolution, one feature and one past per eye. Motion = the game's own motion picture (uv, "where was this before"),
// so moving characters are covered; depth = the game's (0 near, 1 far).
#include "compute_keep.hpp"
#include "dlss.hpp"
#include "core/util/log.h"
#include "core/gfx/ctx_twin.h"
#include <optional>
#include <cmath>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <nvsdk_ngx.h>
#include <nvsdk_ngx_helpers.h>
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>
namespace mod::dlss {
int preset = 0; float mvSign = 1; int test = 0, stat = 0, save = 0, blank = 0;   // test bits: 1 the library's calls go through our drawing hooks, 2 no movement, 4 flat depth, 8 no nudge, 16 fresh start each picture
 bool plain = true, keepCb = false, net = true, swapState = false;
namespace {
template <class T> void drop(T*& p) { if (p) { p->Release(); p = nullptr; } }
std::atomic<int> g_state{0};                 // 0 not started, 1 starting, 2 ready, 3 not available
std::wstring g_dir; ID3D11DeviceContext1* g_c1 = nullptr; ID3DDeviceContextState* g_own = nullptr; ID3D11ComputeShader* g_cs = nullptr;
struct Eye { NVSDK_NGX_Handle* h = nullptr; NVSDK_NGX_Parameter* p = nullptr; ID3D11Texture2D *out = nullptr, *dep = nullptr, *mot = nullptr; ID3D11ShaderResourceView* outSrv = nullptr; ID3D11UnorderedAccessView *depU = nullptr, *motU = nullptr;
    uint32_t w = 0, hgt = 0, ow = 0, oh = 0, frame = 0; int preset = -1; bool failed = false; uint32_t runs = 0;
    ID3D11Texture2D* chk = nullptr; int step = 0, bad = 0, tries = 0; bool alive = false; } g_eye[2];
char g_line[200] = "off"; uint32_t g_resets = 0;
void boot(ID3D11Device* dev) {
    HMODULE self = nullptr; GetModuleHandleExW(6, reinterpret_cast<LPCWSTR>(&g_line), &self); wchar_t f[MAX_PATH]; GetModuleFileNameW(self, f, MAX_PATH); g_dir = f; g_dir.resize(g_dir.find_last_of(L"\\/")); g_dir += L"\\legoswvr";
    const wchar_t* paths[1] = {g_dir.c_str()}; NVSDK_NGX_FeatureCommonInfo info{}; info.PathListInfo.Path = paths; info.PathListInfo.Length = 1;
    const auto r = NVSDK_NGX_D3D11_Init_with_ProjectID("5b1d0c0e-6c1f-4f6d-9e1a-2f0c7a9b3d15", NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0", bvr::log::data_dir(), dev, &info);
    NVSDK_NGX_Parameter* caps = nullptr; int ok = 0; if (NVSDK_NGX_SUCCEED(r) && NVSDK_NGX_SUCCEED(NVSDK_NGX_D3D11_GetCapabilityParameters(&caps)) && caps) caps->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &ok);
    BVR_LOG("[dlss] library %s (result %08X, available %d)", ok ? "ready" : "NOT usable", unsigned(r), ok); if (!ok) snprintf(g_line, sizeof g_line, "not available on this graphics card or driver"); g_state = ok ? 2 : 3;
}
const char* kCs = R"(Texture2D<float> D:register(t0);Texture2D<float2> M:register(t1);RWTexture2D<float> OD:register(u0);RWTexture2D<float2> OM:register(u1);cbuffer K:register(b0){float2 nudge;float2 off;}
[numthreads(8,8,1)]void main(uint3 i:SV_DispatchThreadID){uint w,h;M.GetDimensions(w,h);float2 s=float2(w,h),p=(i.xy+.5)/s,m=M[i.xy],q=(p+m)*s;
// the game holds "where was this last frame" inside the picture; what came in from outside must say so, or the old border is smeared along the edge
float2 out_=(q<.75)*-1.+(q>s-.75)*1.;if(any(abs(m*s)>.5))m+=out_*(abs(m*s)>.5);OD[i.xy]=off.y>0?.5:D[i.xy];OM[i.xy]=off.x>0?0:m+nudge/s;})";
// Automatic = model E from the first picture on: NVIDIA's own choice came out black in this game again and again, also on JJ's first headset run (2026-12-26).
bool g_safe = false, g_dead = false; int model() { return preset == 0 || (g_safe && preset > 6) ? 5 : preset; }
// A feature and its pictures are never freed while the graphics card may still be working with them: they wait for the card's own "done" mark and 30 more pictures.
// Freed at once (headset run H1, 2026-12-26) the driver reported a fault 75 ms later and the game lost its device.
struct Old { NVSDK_NGX_Handle* h; IUnknown* o[6]; ID3D11Query* done; int eye; uint32_t left; bool ok; }; std::vector<Old> g_old;
void retire(ID3D11DeviceContext* c, ID3D11Device* dev, Eye& e) {
    if (!e.h && !e.out) return; Old o{e.h, {e.outSrv, e.depU, e.motU, e.out, e.dep, e.mot}, nullptr, int(&e - g_eye), 30, false};
    D3D11_QUERY_DESC q{D3D11_QUERY_EVENT, 0}; if (SUCCEEDED(dev->CreateQuery(&q, &o.done)) && o.done) c->End(o.done);
    e.h = nullptr; e.outSrv = nullptr; e.depU = e.motU = nullptr; e.out = e.dep = e.mot = nullptr; g_old.push_back(o);
}
bool waiting(int eye) { for (auto& o : g_old) if (o.eye == eye) return true; return false; }
void reap(ID3D11DeviceContext* c) {
    for (size_t i = 0; i < g_old.size();) {
        Old& o = g_old[i]; if (!o.ok) { BOOL b = FALSE; o.ok = !o.done || c->GetData(o.done, &b, sizeof b, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK; }
        if (!o.ok || --o.left) { ++i; continue; }
        if (o.h) NVSDK_NGX_D3D11_ReleaseFeature(o.h); for (auto* x : o.o) if (x) x->Release(); if (o.done) o.done->Release();
        BVR_LOG("[dlss] old model of eye %d freed (the card is done with it)", o.eye); g_old.erase(g_old.begin() + i);
    }
}
// A feature can be born dead, at random, in either eye: it reports success and never writes its picture (every number stays 0, the coverage too). Seen in both eyes here, also in SKVR2 / DS3VR2.
// A fresh start (InReset) does not cure it (headset, 2026-12-26). So each eye's picture is wiped at birth and looked at; until both write, both eyes show the game's own picture, and a dead one is built anew.
void watch(ID3D11DeviceContext* c, ID3D11Device* dev, Eye& e) {
    if (e.preset == -2) return; const int eye = int(&e - g_eye); if (!e.chk) { D3D11_TEXTURE2D_DESC d{64, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0}; if (FAILED(dev->CreateTexture2D(&d, nullptr, &e.chk))) return; }
    const int every = e.alive ? 90 : 4; ++e.step;
    if (e.step == every) { D3D11_BOX b{e.ow / 2 - 32, e.oh / 2, 0, e.ow / 2 + 32, e.oh / 2 + 1, 1}; c->CopySubresourceRegion(e.chk, 0, 0, 0, 0, e.out, 0, &b); }
    if (e.step <= every) return; D3D11_MAPPED_SUBRESOURCE m; if (FAILED(c->Map(e.chk, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) return;
    bool any = false; for (int x = 0; x < 256; ++x) any |= static_cast<uint8_t*>(m.pData)[x] != 0; c->Unmap(e.chk, 0); e.step = 0; if (blank & 1 << eye) { any = false; if (e.bad) blank &= ~(1 << eye); }
    if (any) { if (!e.alive) BVR_LOG("[dlss] eye %d writes its picture (model %d, rebuilt %d times)", eye, e.preset, e.tries); e.alive = true; e.bad = 0; e.tries = 0; return; }
    if (++e.bad < 2) return; e.bad = 0; e.alive = false; if (!net) return;
    if (++e.tries > 6) { g_dead = true; BVR_LOG("[dlss] eye %d writes NOTHING after 6 rebuilds: DLSS off for this session, the game smooths its own picture", eye); return; }
    if (e.tries == 3) g_safe = true;
    BVR_LOG("[dlss] eye %d writes NOTHING (model %d): building it anew, try %d", eye, e.preset, e.tries); e.preset = -2;
}
bool build(ID3D11DeviceContext* c, ID3D11Device* dev, Eye& e, const In& in) {
    const int preset = model();
    if (e.h && e.w == in.w && e.hgt == in.h && e.ow == in.outW && e.oh == in.outH && e.preset == preset) return true;
    if (e.failed && e.w == in.w && e.hgt == in.h && e.ow == in.outW && e.oh == in.outH && e.preset == preset) return false;
    if (e.h && e.w == in.w && e.hgt == in.h && e.ow == in.outW && e.oh == in.outH && waiting(int(&e - g_eye))) return true;   // only the model changed (slider being dragged): one change at a time
    retire(c, dev, e);
    e.w = in.w; e.hgt = in.h; e.ow = in.outW; e.oh = in.outH; e.preset = preset; e.failed = true; e.frame = 0; e.alive = false; e.step = e.bad = 0;
    auto tex = [&](DXGI_FORMAT f, uint32_t w, uint32_t h, ID3D11Texture2D** t) { D3D11_TEXTURE2D_DESC d{w, h, 1, 1, f, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, 0}; return SUCCEEDED(dev->CreateTexture2D(&d, nullptr, t)); };
    if (!tex(DXGI_FORMAT_R8G8B8A8_UNORM, e.ow, e.oh, &e.out) || !tex(DXGI_FORMAT_R32_FLOAT, e.w, e.hgt, &e.dep) || !tex(DXGI_FORMAT_R16G16_FLOAT, e.w, e.hgt, &e.mot)) return false;
    if (FAILED(dev->CreateShaderResourceView(e.out, nullptr, &e.outSrv)) || FAILED(dev->CreateUnorderedAccessView(e.dep, nullptr, &e.depU)) || FAILED(dev->CreateUnorderedAccessView(e.mot, nullptr, &e.motU))) return false;
    { ID3D11UnorderedAccessView* o = nullptr; const float z[4]{}; if (SUCCEEDED(dev->CreateUnorderedAccessView(e.out, nullptr, &o))) { c->ClearUnorderedAccessViewFloat(o, z); o->Release(); } }
    if (!e.p && NVSDK_NGX_FAILED(NVSDK_NGX_D3D11_AllocateParameters(&e.p))) return false;
    const char* keys[] = {NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance};
    for (auto* k : keys) NVSDK_NGX_Parameter_SetUI(e.p, k, unsigned(preset));
    const float q = float(e.w) / e.ow; NVSDK_NGX_DLSS_Create_Params cp{}; cp.Feature.InWidth = e.w; cp.Feature.InHeight = e.hgt; cp.Feature.InTargetWidth = e.ow; cp.Feature.InTargetHeight = e.oh;
    cp.Feature.InPerfQualityValue = q > .9f ? NVSDK_NGX_PerfQuality_Value_DLAA : q > .62f ? NVSDK_NGX_PerfQuality_Value_MaxQuality : q > .54f ? NVSDK_NGX_PerfQuality_Value_Balanced : q > .42f ? NVSDK_NGX_PerfQuality_Value_MaxPerf : NVSDK_NGX_PerfQuality_Value_UltraPerformance;
    cp.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
    const auto r = NGX_D3D11_CREATE_DLSS_EXT(c, &e.h, e.p, &cp); e.failed = NVSDK_NGX_FAILED(r) || !e.h;
    BVR_LOG("[dlss] eye %d: %ux%u -> %ux%u preset %d %s (%08X)", int(&e - g_eye), e.w, e.hgt, e.ow, e.oh, preset, e.failed ? "FAILED" : "ready", unsigned(r)); return !e.failed;
}
}  // namespace
// ONLY on the thread that draws: the start uses the driver's own drawing queue. On a second thread it met the game's drawing there, the queue broke
// and both waited for ever (headset run H4, 2026-12-26: snapshot of the frozen game, both threads in the same driver routine on the same device).
bool ready(ID3D11Device* dev) {
    int z = 0; if (dev && g_state.compare_exchange_strong(z, 1)) { snprintf(g_line, sizeof g_line, "starting"); const ULONGLONG t = GetTickCount64(); boot(dev); BVR_LOG("[dlss] library started on the drawing thread in %llu ms", GetTickCount64() - t); } return g_state == 2 && !g_dead;
}
ID3D11ShaderResourceView* run(ID3D11DeviceContext* c, int eye, const In& in) {
    if (g_state != 2 || !in.colour || !in.depth || !in.motion) return nullptr;
    ID3D11Device* dev = nullptr; c->GetDevice(&dev); Eye& e = g_eye[eye & 1]; std::optional<bvr::gfx::ctxtwin::Straight> straight; if (!(test & 1)) straight.emplace(); ID3D11ShaderResourceView* ret = nullptr;
    if (!g_c1) {
        c->QueryInterface(&g_c1); ID3D11Device1* d1 = nullptr; if (SUCCEEDED(dev->QueryInterface(&d1))) { D3D_FEATURE_LEVEL fl = dev->GetFeatureLevel(), got; d1->CreateDeviceContextState(0, &fl, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1), &got, &g_own); d1->Release(); }
        ID3DBlob *b = nullptr, *er = nullptr; if (SUCCEEDED(D3DCompile(kCs, strlen(kCs), nullptr, nullptr, nullptr, "main", "cs_5_0", 0, 0, &b, &er))) dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_cs); drop(b); drop(er);
    }
    if (g_c1 && g_own && g_cs) {
        const bool sw = swapState; ID3DDeviceContextState* game = nullptr; std::optional<ComputeKeep> keepState; if (sw) g_c1->SwapDeviceContextState(g_own, &game); else keepState.emplace(g_c1);   // the game's drawing state stays untouched
        if (eye == 0) reap(c);
        if (build(c, dev, e, in)) {
            D3D11_TEXTURE2D_DESC dd; in.depth->GetDesc(&dd); D3D11_SHADER_RESOURCE_VIEW_DESC s{}; s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; s.Texture2D.MipLevels = 1;
            s.Format = dd.Format == DXGI_FORMAT_R32G8X24_TYPELESS ? DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS : dd.Format == DXGI_FORMAT_R24G8_TYPELESS ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS : DXGI_FORMAT_R32_FLOAT;
            ID3D11ShaderResourceView *v[2]{}, *z[2]{}; dev->CreateShaderResourceView(in.depth, &s, &v[0]); s.Format = DXGI_FORMAT_R16G16_SNORM; dev->CreateShaderResourceView(in.motion, &s, &v[1]);
            ID3D11UnorderedAccessView *u[2] = {e.depU, e.motU}, *zu[2]{};
            static ID3D11Buffer* cb = nullptr; if (!cb) { D3D11_BUFFER_DESC bd{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0}; dev->CreateBuffer(&bd, nullptr, &cb); }
            const float k[4] = {plain ? in.cam.jx : 0, plain ? in.cam.jy : 0, test & 2 ? 1.f : 0.f, test & 4 ? 1.f : 0.f}; if (cb) { c->UpdateSubresource(cb, 0, nullptr, k, 0, 0); c->CSSetConstantBuffers(0, 1, &cb); }
            c->CSSetShader(g_cs, nullptr, 0); c->CSSetShaderResources(0, 2, v); c->CSSetUnorderedAccessViews(0, 2, u, nullptr); c->Dispatch((e.w + 7) / 8, (e.hgt + 7) / 8, 1);
            { ID3D11Buffer* none = nullptr; if (!keepCb) c->CSSetConstantBuffers(0, 1, &none); c->CSSetShader(nullptr, nullptr, 0); } c->CSSetUnorderedAccessViews(0, 2, zu, nullptr); c->CSSetShaderResources(0, 2, z); drop(v[0]); drop(v[1]);
            if (stat > 0 && in.cam.jx != 0) {                                  // test: the middle pixel's movement next to the sub-pixel nudge
                --stat; ID3D11Texture2D* t = nullptr; D3D11_TEXTURE2D_DESC d{1, 1, 1, 1, DXGI_FORMAT_R16G16_FLOAT, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
                if (SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &t))) { D3D11_BOX b{e.w / 2, e.hgt / 2, 0, e.w / 2 + 1, e.hgt / 2 + 1, 1}; c->CopySubresourceRegion(t, 0, 0, 0, 0, e.mot, 0, &b); D3D11_MAPPED_SUBRESOURCE m;
                    if (SUCCEEDED(c->Map(t, 0, D3D11_MAP_READ, 0, &m))) { const uint16_t* h = static_cast<uint16_t*>(m.pData); auto f = [](uint16_t x) { const int k = x >> 10 & 31; return k ? (x & 0x8000 ? -1.f : 1.f) * std::ldexp(float((x & 1023) | 1024), k - 25) : (x & 0x8000 ? -1.f : 1.f) * std::ldexp(float(x & 1023), -24); };
                        BVR_LOG("[dlss] eye %d nudge %.3f %.3f px, movement of the middle pixel %.3f %.3f px", eye, in.cam.jx, in.cam.jy, f(h[0]) * e.w, f(h[1]) * e.hgt); c->Unmap(t, 0); } t->Release(); }
            }
            if (save > 0) {                                                    // test: the whole movement picture (pairs of half floats) of each eye
                --save; { wchar_t f[300]; auto raw = [&](ID3D11Texture2D* x, const wchar_t* n, UINT bytes) { D3D11_TEXTURE2D_DESC q; x->GetDesc(&q); q.Usage = D3D11_USAGE_STAGING; q.BindFlags = q.MiscFlags = 0; q.CPUAccessFlags = D3D11_CPU_ACCESS_READ; ID3D11Texture2D* y = nullptr; if (FAILED(dev->CreateTexture2D(&q, nullptr, &y))) return; c->CopyResource(y, x); D3D11_MAPPED_SUBRESOURCE m; swprintf_s(f, L"%s\\%s%d_%ux%u.bin", bvr::log::data_dir(), n, eye, q.Width, q.Height); if (SUCCEEDED(c->Map(y, 0, D3D11_MAP_READ, 0, &m))) { if (FILE* o = _wfopen(f, L"wb")) { for (UINT r = 0; r < q.Height; ++r) fwrite(static_cast<char*>(m.pData) + r * m.RowPitch, bytes, q.Width, o); fclose(o); } c->Unmap(y, 0); } y->Release(); }; raw(in.colour, L"colour", 4); raw(e.dep, L"depth", 4); }
                ID3D11Texture2D* t = nullptr; D3D11_TEXTURE2D_DESC d; e.mot->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                if (SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &t))) { c->CopyResource(t, e.mot); D3D11_MAPPED_SUBRESOURCE m; wchar_t f[300]; swprintf_s(f, L"%s\\move%d_%ux%u.bin", bvr::log::data_dir(), eye, e.w, e.hgt);
                    if (SUCCEEDED(c->Map(t, 0, D3D11_MAP_READ, 0, &m))) { if (FILE* o = _wfopen(f, L"wb")) { for (UINT y = 0; y < e.hgt; ++y) fwrite(static_cast<char*>(m.pData) + y * m.RowPitch, 4, e.w, o); fclose(o); } c->Unmap(t, 0); } t->Release(); }
                BVR_LOG("[dlss] movement picture of eye %d saved", eye);
            }
            NVSDK_NGX_D3D11_DLSS_Eval_Params ep{}; ep.Feature.pInColor = in.colour; ep.Feature.pInOutput = e.out; ep.pInDepth = e.dep; ep.pInMotionVectors = e.mot;
            ep.InJitterOffsetX = test & 8 ? 0 : in.cam.jx; ep.InJitterOffsetY = test & 8 ? 0 : in.cam.jy; ep.InRenderSubrectDimensions = {e.w, e.hgt}; ep.InMVScaleX = mvSign * float(e.w); ep.InMVScaleY = mvSign * float(e.hgt);
            ep.InReset = (test & 16) || in.reset || !e.frame || in.frame - e.frame > 6; if (ep.InReset) ++g_resets; e.frame = in.frame;
            const auto r = NGX_D3D11_EVALUATE_DLSS_EXT(c, e.h, e.p, &ep); if (NVSDK_NGX_SUCCEED(r)) { ++e.runs; watch(c, dev, e); const Eye& o = g_eye[(eye & 1) ^ 1]; if (!net || (e.alive && (o.alive || !o.runs))) ret = e.outSrv; } else if (e.runs++ % 600 == 0) BVR_LOG("[dlss] eye %d FAILED %08X", eye, unsigned(r));
        }
        if (sw) { g_c1->SwapDeviceContextState(game, nullptr); drop(game); } else keepState.reset();
    }
    dev->Release(); snprintf(g_line, sizeof g_line, "%s%ux%u -> %ux%u, %u + %u pictures, %u fresh starts", g_dead ? "OFF (writes nothing) " : g_eye[0].alive && g_eye[1].alive ? "both eyes good, " : "NOT both eyes good, ", g_eye[0].w, g_eye[0].hgt, g_eye[0].ow, g_eye[0].oh, g_eye[0].runs, g_eye[1].runs, g_resets); return ret;
}
void forget_safe() { g_safe = g_dead = false; for (auto& e : g_eye) { e.preset = -2; e.tries = 0; } }   // both eyes are built anew with the next picture
void restart() { for (auto& e : g_eye) e.frame = 0; }
const char* line() { return g_line; }
}
