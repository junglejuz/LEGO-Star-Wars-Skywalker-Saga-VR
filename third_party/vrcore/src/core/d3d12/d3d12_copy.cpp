#include "d3d12_copy.hpp"
#include <d3dcompiler.h>
#include <cmath>
#include <cstring>

namespace bvr::d3d12 {
namespace {
constexpr char kCopyShader[] = R"(
Texture2D<float4> srcTex : register(t0);
SamplerState srcSamp : register(s0);
cbuffer Params : register(b0) {
    uint transfer;
    float param;
    float2 invSize;
    float4 crop;
};
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VSOut vs(uint id : SV_VertexID) {
    VSOut o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}
// WINDOW: a quad with four clip-space corners (TL, TR, BL, BR; strip), perspective-correct uv.
cbuffer Corners : register(b1) { float4 corner[4]; };
VSOut vs_screen(uint id : SV_VertexID) {
    VSOut o;
    o.pos = corner[id];
    o.uv = float2(id & 1, id >> 1);
    return o;
}
float3 decodeSRGB(float3 x) {
    float3 lo = x / 12.92;
    float3 hi = pow(max((x + 0.055) / 1.055, 0.0), 2.4);
    return float3(x.r <= 0.04045 ? lo.r : hi.r,
                  x.g <= 0.04045 ? lo.g : hi.g,
                  x.b <= 0.04045 ? lo.b : hi.b);
}
float3 cas5(float2 uv, float sharpness) {
    float3 e = decodeSRGB(saturate(srcTex.Sample(srcSamp, uv).rgb));
    if (sharpness <= 0.001) return e;
    float3 b = decodeSRGB(saturate(srcTex.Sample(srcSamp, uv + float2(0, -invSize.y)).rgb));
    float3 d = decodeSRGB(saturate(srcTex.Sample(srcSamp, uv + float2(-invSize.x, 0)).rgb));
    float3 f = decodeSRGB(saturate(srcTex.Sample(srcSamp, uv + float2( invSize.x, 0)).rgb));
    float3 h = decodeSRGB(saturate(srcTex.Sample(srcSamp, uv + float2(0,  invSize.y)).rgb));
    float3 mn = min(min(min(d, e), min(f, b)), h);
    float3 mx = max(max(max(d, e), max(f, b)), h);
    float3 amp = saturate(min(mn, 1.0 - mx) * rcp(max(mx, 1e-4)));
    amp = sqrt(amp);
    float peak = -1.0 / lerp(8.0, 5.0, saturate(sharpness));
    float3 w = amp * peak;
    return saturate((b * w + d * w + f * w + h * w + e) * rcp(1.0 + 4.0 * w));
}
float4 edge_fill_sample(float2 u, uint mode) {
    float2 c = saturate(u);
    float d = length(u - c);
    float r = d * 0.7 + 0.003;
    float4 acc = srcTex.Sample(srcSamp, c) * 2.0;
    [unroll] for (int k = 0; k < 8; k++) {
        float a = k * 0.78539816;
        float2 o = float2(cos(a), sin(a)) * r;
        acc += srcTex.Sample(srcSamp, saturate(c + o));
    }
    acc /= 10.0;
    float3 rgb = acc.rgb;
    if (mode == 0 || mode == 4) rgb = decodeSRGB(saturate(rgb));
    rgb *= 1.0 / (1.0 + d * 1.5);
    return float4(max(rgb, 0.0), 1.0);
}
float4 ps(VSOut v) : SV_Target {
    uint mode = transfer & 255u;
    bool edgeFill = (transfer & 256u) != 0u;
    float2 uv = crop.xy + v.uv * crop.zw;
    if (mode != 3 && mode != 5 && (any(uv < -0.0005) || any(uv > 1.0005))) {
        return edgeFill ? edge_fill_sample(uv, mode) : float4(0.0, 0.0, 0.0, 1.0);
    }
    if (mode == 4) {
        return float4(cas5(uv, param), 1.0);
    }
    float4 s = srcTex.Sample(srcSamp, uv);
    if (mode == 6) {
        return float4(s.rgb, 1.0);
    }
    if (mode == 3 || mode == 5) {
        if (mode == 5 && ((uv.x < 0.34 && uv.y > 0.62) || (uv.x > 0.72 && uv.y > 0.68))) {
            return float4(0.0, 0.0, 0.0, 0.0);
        }
        float a = saturate(s.a);
        float3 straight = a > 0.002 ? saturate(s.rgb / a) : 0.0;
        return float4(decodeSRGB(straight) * a, a);
    }
    float3 c = s.rgb;
    if (mode == 0) c = decodeSRGB(saturate(c));
    else if (mode == 2) {
        float3 p = pow(saturate(c), 1.0 / 78.84375);
        c = 10000.0 * pow(max(p - 0.8359375, 0.0) / max(18.8515625 - 18.6875 * p, 1e-5), 1.0 / 0.1593017578125);
        c = mul(float3x3(1.660491, -0.587641, -0.072850,
                        -0.124550,  1.132900, -0.008349,
                        -0.018151, -0.100579,  1.118730), c);
        float pw = max(param, 100.0);
        c = max(c, 0.0) / pw;
        c = c / (1.0 + c);
    }
    return float4(max(c, 0.0), 1.0);
}
)";

void barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* res,
             D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    if (from == to) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {res, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    list->ResourceBarrier(1, &b);
}

DXGI_FORMAT srv_format_for(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
        default: return fmt;
    }
}
} // namespace

bool D3D12Copy::initialize(ID3D12Device* device, ID3D12CommandQueue* queue, DXGI_FORMAT dstFormat, std::string& error) {
    if (!device || !queue || queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) {
        error = "D3D12Copy requires valid device and DIRECT queue";
        return false;
    }
    device_ = device;
    queue_ = queue;
    auto ok = [&](HRESULT hr, const char* stage) {
        if (FAILED(hr)) { error = stage; return false; }
        return true;
    };
    if (!ok(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "CreateFence")) return false;
    serial_ = 0;                       // a second start: the new fence begins at 0, the slots must too
    for (auto& s : slots_) s.fence = 0;

    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER params[3]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[0].DescriptorTable = {1, &range};
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[1].Constants = {0, 0, 8};
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[2].Constants = {1, 0, 16};
    params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

    D3D12_STATIC_SAMPLER_DESC samp{};
    samp.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    samp.AddressU = samp.AddressV = samp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samp.MaxLOD = D3D12_FLOAT32_MAX;
    samp.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    samp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC rsd{3, params, 1, &samp, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    Ptr<ID3DBlob> rblob, err, vs, ps;
    if (!ok(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rblob, &err), "SerializeRootSig") ||
        !ok(device_->CreateRootSignature(0, rblob->GetBufferPointer(), rblob->GetBufferSize(), IID_PPV_ARGS(&root_)), "CreateRootSig") ||
        !ok(D3DCompile(kCopyShader, sizeof(kCopyShader), nullptr, nullptr, nullptr, "vs", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err), "CompileVS") ||
        !ok(D3DCompile(kCopyShader, sizeof(kCopyShader), nullptr, nullptr, nullptr, "ps", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err), "CompilePS")) {
        return false;
    }

    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
    p.pRootSignature = root_.Get();
    p.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    p.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    p.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    p.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_ONE;
    p.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_ZERO;
    p.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
    p.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
    p.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
    p.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    p.RasterizerState.DepthClipEnable = TRUE;
    p.DepthStencilState.DepthEnable = FALSE;
    p.SampleMask = UINT_MAX;
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    p.NumRenderTargets = 1;
    p.RTVFormats[0] = dstFormat;
    p.SampleDesc.Count = 1;
    if (!ok(device_->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&pso_)), "CreatePSO")) return false;
    p.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    device_->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&psoUnorm_));
    {   // WINDOW screen PSO (same PS, corner VS); failure only disables the 3D screen
        Ptr<ID3DBlob> vss, e2;
        if (SUCCEEDED(D3DCompile(kCopyShader, sizeof(kCopyShader), nullptr, nullptr, nullptr, "vs_screen", "vs_5_0",
                                 D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vss, &e2))) {
            p.VS = {vss->GetBufferPointer(), vss->GetBufferSize()};
            p.RTVFormats[0] = dstFormat;
            device_->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&psoScreen_));
        }
    }

    for (auto& s : slots_) {
        D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        if (!ok(device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&s.srv)), "CreateSRVHeap")) return false;
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if (!ok(device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&s.rtv)), "CreateRTVHeap") ||
            !ok(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.allocator)), "CreateAlloc") ||
            !ok(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.allocator.Get(), nullptr, IID_PPV_ARGS(&s.list)), "CreateList") ||
            !ok(s.list->Close(), "CloseList")) {
            return false;
        }
    }
    return true;
}

uint64_t D3D12Copy::copy(ID3D12Resource* src, ID3D12Resource* dst, D3D12_RESOURCE_STATES srcState, Transfer transfer, float param) {
    const float full[4] = {0, 0, 1, 1};
    return blit_impl(src, dst, srcState, transfer, param, full, true);
}

uint64_t D3D12Copy::blit_private(ID3D12Resource* src, ID3D12Resource* dst, D3D12_RESOURCE_STATES srcState, Transfer transfer, float param) {
    const float full[4] = {0, 0, 1, 1};
    return blit_impl(src, dst, srcState, transfer, param, full, false);
}

uint64_t D3D12Copy::blit_region(ID3D12Resource* src, ID3D12Resource* dst, D3D12_RESOURCE_STATES srcState, Transfer transfer, const float crop[4], float param, bool edgeFill) {
    return blit_impl(src, dst, srcState, transfer, param, crop, false, edgeFill);
}

uint64_t D3D12Copy::blit_to_backbuffer(ID3D12Resource* src, ID3D12Resource* bb) {
    if (!src || !bb || !fence_ || !psoUnorm_) return 0;
    auto& s = slots_[serial_ % slots_.size()];
    if (fence_->GetCompletedValue() < s.fence) return 0;

    const auto sd = src->GetDesc();
    const auto dd = bb->GetDesc();
    if (sd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || dd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D) return 0;

    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = srv_format_for(sd.Format);
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(src, &srv, s.srv->GetCPUDescriptorHandleForHeapStart());

    D3D12_RENDER_TARGET_VIEW_DESC rtv{};
    rtv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    device_->CreateRenderTargetView(bb, &rtv, s.rtv->GetCPUDescriptorHandleForHeapStart());

    if (FAILED(s.allocator->Reset()) || FAILED(s.list->Reset(s.allocator.Get(), psoUnorm_.Get()))) return 0;

    barrier(s.list.Get(), src, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    barrier(s.list.Get(), bb, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);

    ID3D12DescriptorHeap* heaps[] = {s.srv.Get()};
    s.list->SetDescriptorHeaps(1, heaps);
    s.list->SetGraphicsRootSignature(root_.Get());
    s.list->SetGraphicsRootDescriptorTable(0, s.srv->GetGPUDescriptorHandleForHeapStart());

    struct { uint32_t mode; float param; float invW; float invH; float crop[4]; } cb{};
    cb.mode = static_cast<uint32_t>(Transfer::Passthrough);
    cb.crop[0] = 0.0f; cb.crop[1] = 0.0f; cb.crop[2] = 1.0f; cb.crop[3] = 1.0f;
    s.list->SetGraphicsRoot32BitConstants(1, 8, &cb, 0);

    auto rtvH = s.rtv->GetCPUDescriptorHandleForHeapStart();
    s.list->OMSetRenderTargets(1, &rtvH, FALSE, nullptr);
    D3D12_VIEWPORT vp{0, 0, static_cast<float>(dd.Width), static_cast<float>(dd.Height), 0, 1};
    D3D12_RECT sc{0, 0, static_cast<LONG>(dd.Width), static_cast<LONG>(dd.Height)};
    s.list->RSSetViewports(1, &vp);
    s.list->RSSetScissorRects(1, &sc);
    s.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    s.list->DrawInstanced(3, 1, 0, 0);

    barrier(s.list.Get(), src, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    barrier(s.list.Get(), bb, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    if (FAILED(s.list->Close())) return 0;

    ID3D12CommandList* cl = s.list.Get();
    queue_->ExecuteCommandLists(1, &cl);
    s.fence = ++serial_;
    if (FAILED(queue_->Signal(fence_.Get(), serial_))) return 0;
    return serial_;
}

uint64_t D3D12Copy::blit_impl(ID3D12Resource* src, ID3D12Resource* dst, D3D12_RESOURCE_STATES srcState,
                              Transfer transfer, float param, const float crop[4], bool makeSnapshot, bool edgeFill) {
    if (!src || !dst || !fence_ || !pso_) return 0;
    auto& s = slots_[serial_ % slots_.size()];
    if (fence_->GetCompletedValue() < s.fence) return 0;

    const auto sd = src->GetDesc();
    const auto dd = dst->GetDesc();
    if (sd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || dd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D) return 0;

    ID3D12Resource* sampleRes = src;
    if (makeSnapshot) {
        if (!s.scratch || s.scratch->GetDesc().Width != sd.Width ||
            s.scratch->GetDesc().Height != sd.Height || s.scratch->GetDesc().Format != sd.Format) {
            s.scratch.Reset();
            auto desc = sd;
            desc.Flags = D3D12_RESOURCE_FLAG_NONE;
            desc.MipLevels = 1;
            D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
            if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&s.scratch)))) {
                return 0;
            }
        }
        sampleRes = s.scratch.Get();
    }

    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = srv_format_for(sd.Format);
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(sampleRes, &srv, s.srv->GetCPUDescriptorHandleForHeapStart());

    D3D12_RENDER_TARGET_VIEW_DESC rtv{};
    rtv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    device_->CreateRenderTargetView(dst, &rtv, s.rtv->GetCPUDescriptorHandleForHeapStart());

    if (FAILED(s.allocator->Reset()) || FAILED(s.list->Reset(s.allocator.Get(), pso_.Get()))) return 0;

    if (makeSnapshot) {
        barrier(s.list.Get(), src, srcState, D3D12_RESOURCE_STATE_COPY_SOURCE);
        barrier(s.list.Get(), s.scratch.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
        s.list->CopyResource(s.scratch.Get(), src);
        barrier(s.list.Get(), src, D3D12_RESOURCE_STATE_COPY_SOURCE, srcState);
        barrier(s.list.Get(), s.scratch.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    } else {
        barrier(s.list.Get(), src, srcState, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

    ID3D12DescriptorHeap* heaps[] = {s.srv.Get()};
    s.list->SetDescriptorHeaps(1, heaps);
    s.list->SetGraphicsRootSignature(root_.Get());
    s.list->SetGraphicsRootDescriptorTable(0, s.srv->GetGPUDescriptorHandleForHeapStart());

    struct { uint32_t mode; float param; float invW; float invH; float crop[4]; } cb{};
    cb.mode = static_cast<uint32_t>(transfer) | (edgeFill ? 256u : 0u);
    cb.param = param;
    cb.invW = sd.Width > 0 ? 1.0f / static_cast<float>(sd.Width) : 0.0f;
    cb.invH = sd.Height > 0 ? 1.0f / static_cast<float>(sd.Height) : 0.0f;
    std::memcpy(cb.crop, crop, 16);
    s.list->SetGraphicsRoot32BitConstants(1, 8, &cb, 0);

    auto rtvH = s.rtv->GetCPUDescriptorHandleForHeapStart();
    s.list->OMSetRenderTargets(1, &rtvH, FALSE, nullptr);
    D3D12_VIEWPORT vp{0, 0, static_cast<float>(dd.Width), static_cast<float>(dd.Height), 0, 1};
    D3D12_RECT sc{0, 0, static_cast<LONG>(dd.Width), static_cast<LONG>(dd.Height)};
    s.list->RSSetViewports(1, &vp);
    s.list->RSSetScissorRects(1, &sc);
    s.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    s.list->DrawInstanced(3, 1, 0, 0);

    if (!makeSnapshot) {
        barrier(s.list.Get(), src, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, srcState);
    }
    if (FAILED(s.list->Close())) return 0;

    ID3D12CommandList* cl = s.list.Get();
    queue_->ExecuteCommandLists(1, &cl);
    s.fence = ++serial_;
    if (FAILED(queue_->Signal(fence_.Get(), serial_))) return 0;
    return serial_;
}

uint64_t D3D12Copy::blit_screen(ID3D12Resource* src, ID3D12Resource* dst, D3D12_RESOURCE_STATES srcState,
                               Transfer transfer, float param, const float clip[16]) {
    if (!src || !dst || !fence_ || !psoScreen_) return 0;
    auto& s = slots_[serial_ % slots_.size()];
    if (fence_->GetCompletedValue() < s.fence) return 0;
    const auto sd = src->GetDesc();
    const auto dd = dst->GetDesc();
    if (sd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || dd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D) return 0;

    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = srv_format_for(sd.Format);
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(src, &srv, s.srv->GetCPUDescriptorHandleForHeapStart());
    D3D12_RENDER_TARGET_VIEW_DESC rtv{};
    rtv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    device_->CreateRenderTargetView(dst, &rtv, s.rtv->GetCPUDescriptorHandleForHeapStart());

    if (FAILED(s.allocator->Reset()) || FAILED(s.list->Reset(s.allocator.Get(), psoScreen_.Get()))) return 0;
    barrier(s.list.Get(), src, srcState, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    auto rtvH = s.rtv->GetCPUDescriptorHandleForHeapStart();
    const float black[4] = {0, 0, 0, 1};
    s.list->ClearRenderTargetView(rtvH, black, 0, nullptr);
    ID3D12DescriptorHeap* heaps[] = {s.srv.Get()};
    s.list->SetDescriptorHeaps(1, heaps);
    s.list->SetGraphicsRootSignature(root_.Get());
    s.list->SetGraphicsRootDescriptorTable(0, s.srv->GetGPUDescriptorHandleForHeapStart());
    struct { uint32_t mode; float param; float invW; float invH; float crop[4]; } cb{};
    cb.mode = static_cast<uint32_t>(transfer);
    cb.param = param;
    cb.invW = sd.Width > 0 ? 1.0f / static_cast<float>(sd.Width) : 0.0f;
    cb.invH = sd.Height > 0 ? 1.0f / static_cast<float>(sd.Height) : 0.0f;
    cb.crop[2] = cb.crop[3] = 1.0f;
    s.list->SetGraphicsRoot32BitConstants(1, 8, &cb, 0);
    s.list->SetGraphicsRoot32BitConstants(2, 16, clip, 0);
    s.list->OMSetRenderTargets(1, &rtvH, FALSE, nullptr);
    D3D12_VIEWPORT vp{0, 0, static_cast<float>(dd.Width), static_cast<float>(dd.Height), 0, 1};
    D3D12_RECT sc{0, 0, static_cast<LONG>(dd.Width), static_cast<LONG>(dd.Height)};
    s.list->RSSetViewports(1, &vp);
    s.list->RSSetScissorRects(1, &sc);
    s.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    s.list->DrawInstanced(4, 1, 0, 0);
    barrier(s.list.Get(), src, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, srcState);
    if (FAILED(s.list->Close())) return 0;
    ID3D12CommandList* cl = s.list.Get();
    queue_->ExecuteCommandLists(1, &cl);
    s.fence = ++serial_;
    if (FAILED(queue_->Signal(fence_.Get(), serial_))) return 0;
    return serial_;
}

uint64_t D3D12Copy::clear_black(ID3D12Resource* dst) {
    if (!dst || !fence_) return 0;
    auto& s = slots_[serial_ % slots_.size()];
    if (fence_->GetCompletedValue() < s.fence) return 0;
    if (FAILED(s.allocator->Reset()) || FAILED(s.list->Reset(s.allocator.Get(), nullptr))) return 0;
    D3D12_RENDER_TARGET_VIEW_DESC rtv{};
    rtv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    auto h = s.rtv->GetCPUDescriptorHandleForHeapStart();
    device_->CreateRenderTargetView(dst, &rtv, h);
    const float black[4] = {0, 0, 0, 1};
    s.list->ClearRenderTargetView(h, black, 0, nullptr);
    if (FAILED(s.list->Close())) return 0;
    ID3D12CommandList* cl = s.list.Get();
    queue_->ExecuteCommandLists(1, &cl);
    s.fence = ++serial_;
    return SUCCEEDED(queue_->Signal(fence_.Get(), serial_)) ? serial_ : 0;
}

bool D3D12Copy::drain(DWORD timeoutMs) {
    if (!fence_ || fence_->GetCompletedValue() >= serial_) return true;
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!ev) return false;
    bool ok = SUCCEEDED(fence_->SetEventOnCompletion(serial_, ev)) &&
              WaitForSingleObject(ev, timeoutMs) == WAIT_OBJECT_0;
    CloseHandle(ev);
    return ok;
}

} // namespace bvr::d3d12
