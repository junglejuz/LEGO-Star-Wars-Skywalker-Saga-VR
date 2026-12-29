#pragma once
// vrcore Stereo Rebuild "recon" on D3D12 (D3 2026-12-11): the SAME shaders and constant block as recon.cpp (AKN's rebuild, GPL-3.0),
// run on the game's own queue. Drop-in shape of acbfcore's D3D12Recon::run so a game can A/B the two with one switch.
// Settings / commands / status line are recon.cpp's (`recon <key> N`, vrc_recon_diag).
#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>

namespace bvr::rebuild {

class Recon12 {
public:
    ~Recon12();
    bool initialize(ID3D12Device* device, ID3D12CommandQueue* queue, std::string& error);
    bool ready() const { return ready_; }
    void forget();   // both eyes' histories (load, cut, mode change)

    // At Present, after DLSS. color = the drawn eye's picture (headset size), depth = its depth (render or picture size); both in
    // COMMON. Matrices: row-vector D3D layout (translation at [12..14]); PdJ = the lens the depth was drawn with, PdU = the picture's
    // lens (same as PdJ when there is no jitter or the picture is the un-upscaled one), Po = the rebuilt eye's lens.
    // post = true when color is an upscaled picture larger than the depth. Returns the rebuilt eye (COMMON) or null.
    // objectUv (optional, R16G16_FLOAT, the depth's size, COMMON): how far the object at each pixel moved in the last tick, camera left out, in
    // uv (now - then); kept with the eye's picture. ticks = game ticks between the other eye's picture and this one.
    // Records and executes its own command list on the queue (ordered before anything the caller submits after).
    ID3D12Resource* run(int drawnEye, ID3D12Resource* color, ID3D12Resource* depth, const double Vd[16], const double PdJ[16],
                        const double PdU[16], const double Vo[16], const double Po[16], bool post,
                        ID3D12Resource* objectUv = nullptr, double ticks = 1.0);
    bool drain(unsigned timeoutMs = 2000);
    double cpu_ms = 0;

private:
    template <class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    static constexpr int kRing = 4;
    static constexpr int kDesc = 11;            // t0..t5, u0..u4
    static constexpr UINT kCbStride = 768;      // 132 floats, 256-aligned
    struct Real {
        Ptr<ID3D12Resource> col, dep, obj;
        bool objOk = false;
        UINT w = 0, h = 0, dw = 0, dh = 0;
        DXGI_FORMAT cf = DXGI_FORMAT_UNKNOWN, df = DXGI_FORMAT_UNKNOWN;
        double V[16]{}, P[16]{}, ju = 0, jv = 0;   // ju, jv: the depth's sub-pixel nudge (uv)
        unsigned long long frame = 0;
        bool ok = false, post = false;
    } real_[2];
    Ptr<ID3D12Device> dev_;
    Ptr<ID3D12CommandQueue> queue_;
    Ptr<ID3D12Fence> fence_;
    Ptr<ID3D12RootSignature> root_;
    Ptr<ID3D12PipelineState> psoClear_, psoForward_, psoLf_, psoResolve_;
    Ptr<ID3D12DescriptorHeap> heap_;
    Ptr<ID3D12Resource> cb_, counters_;
    Ptr<ID3D12CommandAllocator> alloc_[kRing];
    Ptr<ID3D12GraphicsCommandList> list_[kRing];
    uint64_t slotFence_[kRing]{};
    uint64_t serial_ = 0;
    int ring_ = 0;
    Ptr<ID3D12Resource> key_, lf_, out_[2];
    UINT kw_ = 0, kh_ = 0, ow_ = 0, oh_ = 0;
    DXGI_FORMAT of_ = DXGI_FORMAT_UNKNOWN;
    bool ready_ = false;

    bool keep_real(ID3D12GraphicsCommandList* l, int eye, ID3D12Resource* color, ID3D12Resource* depth, const double V[16],
                   const double P[16], bool post, unsigned long long frame, ID3D12Resource* obj);
    bool ensure_work(UINT kw, UINT kh, UINT ow, UINT oh, DXGI_FORMAT of);
};

}  // namespace bvr::rebuild
