#pragma once
#include <d3d11_1.h>
namespace mod {
// SwapDeviceContextState would be simpler, but Direct3D 11 then changes its drawing functions under our hooks (2026-12-25: newer DLSS models black, VR panel empty).
// DLSS and our small copy step only touch the compute stage; exactly that is put back afterwards (plus the drawing targets: the game's depth picture must be free to be read).
struct ComputeKeep {
    ID3D11DeviceContext1* c; ID3D11ComputeShader* cs = nullptr; ID3D11ClassInstance* ci[8]{}; UINT nci = 8; ID3D11ShaderResourceView* s[32]{}; ID3D11UnorderedAccessView* u[8]{}; ID3D11SamplerState* m[16]{}; ID3D11Buffer* b[14]{}; UINT first[14]{}, num[14]{}; ID3D11RenderTargetView* rt[8]{}; ID3D11DepthStencilView* ds = nullptr;
    template <class T> static void let(T*& p) { if (p) { p->Release(); p = nullptr; } }
    explicit ComputeKeep(ID3D11DeviceContext1* x) : c(x) {
        c->CSGetShader(&cs, ci, &nci); c->CSGetShaderResources(0, 32, s); c->CSGetUnorderedAccessViews(0, 8, u); c->CSGetSamplers(0, 16, m); c->CSGetConstantBuffers1(0, 14, b, first, num); c->OMGetRenderTargets(8, rt, &ds); c->OMSetRenderTargets(0, nullptr, nullptr);
    }
    ~ComputeKeep() {
        ID3D11UnorderedAccessView* zu[8]{}; ID3D11ShaderResourceView* zs[32]{}; c->CSSetUnorderedAccessViews(0, 8, zu, nullptr); c->CSSetShaderResources(0, 32, zs);
        UINT n = 8; while (n && !rt[n - 1]) --n; c->OMSetRenderTargets(n, n ? rt : nullptr, ds);
        c->CSSetShader(cs, ci, nci); c->CSSetShaderResources(0, 32, s); const UINT keep[8] = {~0u,~0u,~0u,~0u,~0u,~0u,~0u,~0u}; c->CSSetUnorderedAccessViews(0, 8, u, keep); c->CSSetSamplers(0, 16, m);
        for (UINT i = 0; i < 14; ++i) { if (b[i]) c->CSSetConstantBuffers1(i, 1, &b[i], &first[i], &num[i]); else c->CSSetConstantBuffers(i, 1, &b[i]); }
        let(cs); for (auto*& x : ci) let(x); for (auto*& x : s) let(x); for (auto*& x : u) let(x); for (auto*& x : m) let(x); for (auto*& x : b) let(x); for (auto*& x : rt) let(x); let(ds);
    }
};
}
