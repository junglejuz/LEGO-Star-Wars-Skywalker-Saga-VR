// vrcore Stereo Rebuild "recon" on D3D12 (D3 2026-12-11). Same HLSL + constant block as recon.cpp (GPL-3.0, see its header);
// this file only does the D3D12 plumbing: root signature, descriptors, barriers, own command lists on the game's queue, and each
// eye's last real frame (picture + depth copies, kept by us: the game's targets are reused before the other eye needs them).
#include "recon12.h"
#include "recon.h"
#include "../util/log.h"

#include <d3dcompiler.h>
#include <windows.h>
#include <chrono>
#include <cstring>
#include <string>

namespace bvr::rebuild {
namespace {

const char kClearKey[] = R"HLSL(
[numthreads(16, 8, 1)] void clearkey(uint3 t : SV_DispatchThreadID) {
    if (t.x < (uint)KSz.x && t.y < (uint)KSz.y) Nearest[t.xy] = NONE;
}
)HLSL";

DXGI_FORMAT colour_typeless(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_TYPELESS;
    case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_TYPELESS;
    case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_TYPELESS;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_TYPELESS;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}
DXGI_FORMAT colour_raw(DXGI_FORMAT typeless) {   // read and write the stored values as they are (no sRGB conversion either way)
    switch (typeless) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}
DXGI_FORMAT depth_typeless(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_D32_FLOAT: case DXGI_FORMAT_R32_FLOAT: case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_TYPELESS;
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: case DXGI_FORMAT_R32G8X24_TYPELESS: case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS: return DXGI_FORMAT_R32G8X24_TYPELESS;
    case DXGI_FORMAT_D24_UNORM_S8_UINT: case DXGI_FORMAT_R24G8_TYPELESS: case DXGI_FORMAT_R24_UNORM_X8_TYPELESS: return DXGI_FORMAT_R24G8_TYPELESS;
    case DXGI_FORMAT_D16_UNORM: case DXGI_FORMAT_R16_UNORM: case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_TYPELESS;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}
DXGI_FORMAT depth_read(DXGI_FORMAT typeless) {
    switch (typeless) {
    case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_UNORM;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}
void bar(ID3D12GraphicsCommandList* l, ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
    if (!r || a == b) return;
    D3D12_RESOURCE_BARRIER x{};
    x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    x.Transition.pResource = r; x.Transition.StateBefore = a; x.Transition.StateAfter = b;
    x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    l->ResourceBarrier(1, &x);
}
void uav_bar(ID3D12GraphicsCommandList* l) {
    D3D12_RESOURCE_BARRIER x{};
    x.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    l->ResourceBarrier(1, &x);
}
bool tex(ID3D12Device* d, UINT w, UINT h, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS fl, D3D12_RESOURCE_STATES st,
         Microsoft::WRL::ComPtr<ID3D12Resource>& out) {
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; rd.Width = w; rd.Height = h; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
    rd.Format = f; rd.SampleDesc.Count = 1; rd.Flags = fl;
    out.Reset();
    return SUCCEEDED(d->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, st, nullptr, IID_PPV_ARGS(&out)));
}
double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

Recon12::~Recon12() { drain(2000); }

bool Recon12::initialize(ID3D12Device* device, ID3D12CommandQueue* queue, std::string& error) {
    if (!device || !queue) { error = "recon12: no device / queue"; return false; }
    dev_ = device; queue_ = queue;
    auto ok = [&](HRESULT hr, const char* what) { if (FAILED(hr)) { error = std::string("recon12: ") + what; return false; } return true; };
    if (!ok(dev_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "fence")) return false;

    D3D12_DESCRIPTOR_RANGE ranges[2]{};
    ranges[0] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 6, 0, 0, 0};
    ranges[1] = {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 5, 0, 0, 6};
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; params[0].Descriptor = {0, 0};
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; params[1].DescriptorTable = {2, ranges};
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_STATIC_SAMPLER_DESC samp{};
    samp.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    samp.AddressU = samp.AddressV = samp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samp.MaxLOD = D3D12_FLOAT32_MAX; samp.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    samp.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_ROOT_SIGNATURE_DESC rsd{2, params, 1, &samp, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    Ptr<ID3DBlob> rb, err;
    if (!ok(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rb, &err), "root signature") ||
        !ok(dev_->CreateRootSignature(0, rb->GetBufferPointer(), rb->GetBufferSize(), IID_PPV_ARGS(&root_)), "root signature create"))
        return false;

    const double t0 = now_ms();
    const std::string src = std::string(vrc_recon_hlsl()) + kClearKey;
    auto build = [&](const char* entry, Ptr<ID3D12PipelineState>& out) {
        Ptr<ID3DBlob> code, e;
        if (FAILED(D3DCompile(src.data(), src.size(), "vrcore_recon12", nullptr, nullptr, entry, "cs_5_0", (1 << 15), 0, &code, &e))) {
            error = std::string("recon12: compile ") + entry + ": " + (e ? static_cast<const char*>(e->GetBufferPointer()) : "?");
            return false;
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = root_.Get(); pd.CS = {code->GetBufferPointer(), code->GetBufferSize()};
        return ok(dev_->CreateComputePipelineState(&pd, IID_PPV_ARGS(&out)), entry);
    };
    if (!build("clearkey", psoClear_) || !build("forward", psoForward_) || !build("lfmatch", psoLf_) || !build("resolve", psoResolve_))
        return false;

    D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kRing * kDesc, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    if (!ok(dev_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap_)), "descriptor heap")) return false;
    for (int i = 0; i < kRing; ++i)
        if (!ok(dev_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc_[i])), "allocator") ||
            !ok(dev_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc_[i].Get(), nullptr, IID_PPV_ARGS(&list_[i])), "list") ||
            !ok(list_[i]->Close(), "list close"))
            return false;
    D3D12_HEAP_PROPERTIES up{D3D12_HEAP_TYPE_UPLOAD}, def{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC bd{};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1;
    bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    bd.Width = kRing * kCbStride;
    if (!ok(dev_->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&cb_)), "constants"))
        return false;
    bd.Width = 64; bd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    if (!ok(dev_->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&counters_)), "counters"))
        return false;
    ready_ = true;
    BVR_LOG("recon12: ready (the core rebuild on D3D12, 4 shaders built in %.0f ms)", now_ms() - t0);
    return true;
}

void Recon12::forget() { for (auto& r : real_) r.ok = false; }

bool Recon12::ensure_work(UINT kw, UINT kh, UINT ow, UINT oh, DXGI_FORMAT of) {
    if (key_ && kw == kw_ && kh == kh_ && ow == ow_ && oh == oh_ && of == of_) return true;
    if (out_[0] && queue_) queue_->Signal(fence_.Get(), ++serial_);   // others (the headset link's blit) may still read the old pictures
    drain(2000);
    const auto U = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    if (!tex(dev_.Get(), kw, kh, DXGI_FORMAT_R32_UINT, U, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, key_) ||
        !tex(dev_.Get(), (ow + 15) / 16, (oh + 15) / 16, DXGI_FORMAT_R16G16B16A16_FLOAT, U, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, lf_) ||
        !tex(dev_.Get(), ow, oh, of, U, D3D12_RESOURCE_STATE_COMMON, out_[0]) ||
        !tex(dev_.Get(), ow, oh, of, U, D3D12_RESOURCE_STATE_COMMON, out_[1])) {
        BVR_LOG("recon12: work textures %ux%u (key %ux%u) format %d FAILED", ow, oh, kw, kh, (int)of);
        key_.Reset(); return false;
    }
    kw_ = kw; kh_ = kh; ow_ = ow; oh_ = oh; of_ = of;
    BVR_LOG("recon12: rebuilt eye %ux%u format %d, key map %ux%u (the depth's size)", ow, oh, (int)of, kw, kh);
    return true;
}

// our copies rest in COPY_DEST between frames
bool Recon12::keep_real(ID3D12GraphicsCommandList* l, int eye, ID3D12Resource* color, ID3D12Resource* depth, const double V[16],
                        const double P[16], bool post, unsigned long long frame, ID3D12Resource* obj) {
    Real& r = real_[eye];
    const D3D12_RESOURCE_DESC cd = color->GetDesc(), dd = depth->GetDesc();
    if (cd.SampleDesc.Count != 1 || dd.SampleDesc.Count != 1) return false;
    const DXGI_FORMAT ct = colour_typeless(cd.Format), dt = depth_typeless(dd.Format);
    if (ct == DXGI_FORMAT_UNKNOWN || dt == DXGI_FORMAT_UNKNOWN) {
        static int n = 0;
        if (n++ < 3) BVR_LOG("recon12: picture format %d / depth format %d not handled - not rebuilt", (int)cd.Format, (int)dd.Format);
        return false;
    }
    if (!r.col || r.w != cd.Width || r.h != cd.Height || r.cf != ct || r.dw != dd.Width || r.dh != dd.Height || r.df != dt) {
        drain(2000);
        if (!tex(dev_.Get(), (UINT)cd.Width, cd.Height, ct, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST, r.col) ||
            !tex(dev_.Get(), (UINT)dd.Width, dd.Height, dt, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST, r.dep)) {
            BVR_LOG("recon12: eye %d copies FAILED", eye); r.col.Reset(); return false;
        }
        r.w = (UINT)cd.Width; r.h = cd.Height; r.cf = ct; r.dw = (UINT)dd.Width; r.dh = dd.Height; r.df = dt; r.ok = false;
        BVR_LOG("recon12: eye %d real frame %ux%u f%d, depth %ux%u f%d (copied)", eye, r.w, r.h, (int)cd.Format, r.dw, r.dh, (int)dd.Format);
    }
    l->CopyResource(r.col.Get(), color);   // inputs in COMMON: promoted to COPY_SOURCE for the copy
    l->CopyResource(r.dep.Get(), depth);
    r.objOk = false;
    if (obj) {
        const D3D12_RESOURCE_DESC od = obj->GetDesc();
        if (od.Format == DXGI_FORMAT_R16G16_FLOAT && od.Width == dd.Width && od.Height == dd.Height && od.MipLevels == 1 && od.SampleDesc.Count == 1) {
            if (r.obj && (r.obj->GetDesc().Width != od.Width || r.obj->GetDesc().Height != od.Height)) { drain(2000); r.obj.Reset(); }
            if (r.obj || tex(dev_.Get(), (UINT)od.Width, od.Height, od.Format, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST, r.obj)) {
                l->CopyResource(r.obj.Get(), obj); r.objOk = true;
            }
        }
    }
    memcpy(r.V, V, sizeof(r.V)); memcpy(r.P, P, sizeof(r.P));
    r.frame = frame; r.post = post; r.ok = true;
    return true;
}

ID3D12Resource* Recon12::run(int drawn, ID3D12Resource* color, ID3D12Resource* depth, const double Vd[16], const double PdJ[16],
                             const double PdU[16], const double Vo[16], const double Po[16], bool post, ID3D12Resource* objectUv, double ticks) {
    if (!ready_ || drawn < 0 || drawn > 1 || !color || !depth || !vrc_recon_on()) return nullptr;
    const double t0 = now_ms();
    const int other = drawn ^ 1;
    const unsigned long long frame = vrc_recon_next_frame(drawn);

    const int slot = ring_; ring_ = (ring_ + 1) % kRing;
    if (fence_->GetCompletedValue() < slotFence_[slot]) {
        HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (ev) { fence_->SetEventOnCompletion(slotFence_[slot], ev); WaitForSingleObject(ev, 100); CloseHandle(ev); }
        if (fence_->GetCompletedValue() < slotFence_[slot]) return nullptr;
    }
    ID3D12GraphicsCommandList* l = list_[slot].Get();
    if (FAILED(alloc_[slot]->Reset()) || FAILED(l->Reset(alloc_[slot].Get(), nullptr))) return nullptr;

    bool good = keep_real(l, drawn, color, depth, Vd, PdU, post, frame, objectUv);
    if (good) {
        const double pw = PdJ[11] != 0 ? PdJ[11] : 1.0;
        real_[drawn].ju = (PdJ[8] - PdU[8]) / pw * 0.5; real_[drawn].jv = -(PdJ[9] - PdU[9]) / pw * 0.5;
    }
    const Real& d = real_[drawn];
    const Real& h = real_[other];
    if (good && !post && (d.dw != d.w || d.dh != d.h)) {
        static int n = 0;
        if (n++ < 3) BVR_LOG("recon12: depth %ux%u differs from the picture %ux%u - give post=true for an upscaled picture", d.dw, d.dh, d.w, d.h);
        good = false;
    }
    if (good && post && (d.dw > d.w || d.dh > d.h)) good = false;
    const DXGI_FORMAT of = good ? colour_raw(d.cf) : DXGI_FORMAT_UNKNOWN;
    if (good && !ensure_work(d.dw, d.dh, d.w, d.h, of)) good = false;
    const bool hist = good && vrc_recon_history_on() && h.ok && h.post == post && h.frame + 3 >= frame && h.w == d.w && h.h == d.h;

    float cb[132]{};
    bool histOk = false, counting = false;
    if (good) {
        ReconSizes ds{d.w, d.h, d.dw, d.dh};
        ReconHist hh{h.ok, h.dw, h.dh, h.V, h.P, h.ju, h.jv, h.objOk && ticks > 0 && ticks < 4 ? ticks : 0.0};
        good = vrc_recon_pack(drawn, post, hist, ds, hh, Vd, PdJ, PdU, Vo, Po, cb, &histOk, &counting);
        cb[100] = 0.0f;   // no pixel counters on D3D12 yet (nothing reads them back)
        cb[103] = 0.0f;   // no rebuilt-eye depth out (no texture for it here)
    }
    if (!good) {   // still close and run the list: the copy into our history happened
        l->Close();
        ID3D12CommandList* cl = l; queue_->ExecuteCommandLists(1, &cl);
        slotFence_[slot] = ++serial_; queue_->Signal(fence_.Get(), serial_);
        return nullptr;
    }
    {
        void* m = nullptr; D3D12_RANGE none{0, 0};
        if (FAILED(cb_->Map(0, &none, &m)) || !m) { l->Close(); return nullptr; }
        memcpy(static_cast<char*>(m) + size_t(slot) * kCbStride, cb, sizeof(cb));
        cb_->Unmap(0, nullptr);
    }
    // descriptors: t0 depth, t1 picture, t2 history depth, t3 history picture, t4 LF map, t5 history object motion | u0 key, u1 out, u2 counters, u3 LF map, u4 none
    const UINT inc = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = heap_->GetCPUDescriptorHandleForHeapStart(); cpu.ptr += size_t(slot) * kDesc * inc;
    D3D12_GPU_DESCRIPTOR_HANDLE gpu = heap_->GetGPUDescriptorHandleForHeapStart(); gpu.ptr += UINT64(slot) * kDesc * inc;
    auto at = [&](int i) { D3D12_CPU_DESCRIPTOR_HANDLE c = cpu; c.ptr += size_t(i) * inc; return c; };
    auto srv = [&](int i, ID3D12Resource* r, DXGI_FORMAT f) {
        D3D12_SHADER_RESOURCE_VIEW_DESC s{};
        s.Format = f; s.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        s.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; s.Texture2D.MipLevels = 1;
        dev_->CreateShaderResourceView(r, &s, at(i));
    };
    auto uav = [&](int i, ID3D12Resource* r, DXGI_FORMAT f) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
        u.Format = f; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        dev_->CreateUnorderedAccessView(r, nullptr, &u, at(i));
    };
    srv(0, d.dep.Get(), depth_read(d.df));
    srv(1, d.col.Get(), colour_raw(d.cf));
    srv(2, histOk ? h.dep.Get() : nullptr, histOk ? depth_read(h.df) : DXGI_FORMAT_R32_FLOAT);
    srv(3, histOk ? h.col.Get() : nullptr, histOk ? colour_raw(h.cf) : DXGI_FORMAT_R8G8B8A8_UNORM);
    srv(4, lf_.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT);
    const bool objOk = histOk && cb[127] > 0.0f;
    srv(5, objOk ? h.obj.Get() : nullptr, DXGI_FORMAT_R16G16_FLOAT);
    uav(6, key_.Get(), DXGI_FORMAT_R32_UINT);
    uav(7, out_[other].Get(), of);
    {
        D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
        u.Format = DXGI_FORMAT_R32_TYPELESS; u.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        u.Buffer.NumElements = 16; u.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
        dev_->CreateUnorderedAccessView(counters_.Get(), nullptr, &u, at(8));
    }
    uav(9, lf_.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT);
    uav(10, nullptr, DXGI_FORMAT_R32_FLOAT);

    // states: our copies COPY_DEST -> shader read; out COMMON -> UAV; key + LF rest in UAV
    bar(l, d.col.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    bar(l, d.dep.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    if (histOk) {
        bar(l, h.col.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        bar(l, h.dep.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        if (objOk) bar(l, h.obj.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    bar(l, out_[other].Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12DescriptorHeap* heaps[] = {heap_.Get()};
    l->SetDescriptorHeaps(1, heaps);
    l->SetComputeRootSignature(root_.Get());
    l->SetComputeRootConstantBufferView(0, cb_->GetGPUVirtualAddress() + UINT64(slot) * kCbStride);
    l->SetComputeRootDescriptorTable(1, gpu);
    l->SetPipelineState(psoClear_.Get());
    l->Dispatch((d.dw + 15) / 16, (d.dh + 7) / 8, 1);
    uav_bar(l);
    l->SetPipelineState(psoForward_.Get());
    l->Dispatch((d.dw + 15) / 16, (d.dh + 7) / 8, 1);
    uav_bar(l);
    if (cb[102] > 0.5f) {   // LF match map (needs the history)
        l->SetPipelineState(psoLf_.Get());
        l->Dispatch(((d.w + 15) / 16 + 7) / 8, ((d.h + 15) / 16 + 7) / 8, 1);
        uav_bar(l);
    }
    bar(l, lf_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    l->SetPipelineState(psoResolve_.Get());
    l->Dispatch((d.w + 7) / 8, (d.h + 7) / 8, 1);
    bar(l, lf_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    bar(l, out_[other].Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
    bar(l, d.col.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    bar(l, d.dep.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    if (histOk) {
        bar(l, h.col.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
        bar(l, h.dep.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
        if (objOk) bar(l, h.obj.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    }
    if (FAILED(l->Close())) return nullptr;
    ID3D12CommandList* cl = l;
    queue_->ExecuteCommandLists(1, &cl);
    slotFence_[slot] = ++serial_;
    queue_->Signal(fence_.Get(), serial_);
    const double ms = now_ms() - t0;
    cpu_ms = cpu_ms > 0 ? cpu_ms * 0.9 + ms * 0.1 : ms;
    return out_[other].Get();
}

bool Recon12::drain(unsigned timeoutMs) {
    if (!fence_ || fence_->GetCompletedValue() >= serial_) return true;
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!ev) return false;
    const bool ok = SUCCEEDED(fence_->SetEventOnCompletion(serial_, ev)) && WaitForSingleObject(ev, timeoutMs) == WAIT_OBJECT_0;
    CloseHandle(ev);
    return ok;
}

}  // namespace bvr::rebuild
