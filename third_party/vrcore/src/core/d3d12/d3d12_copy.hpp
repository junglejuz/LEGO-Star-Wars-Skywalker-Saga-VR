#pragma once
#include <d3d12.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <string>

namespace bvr::d3d12 {

enum class Transfer : uint32_t {
    Srgb       = 0, // Source is sRGB-encoded (e.g. R8G8B8A8_UNORM backbuffer) -> decode to linear for sRGB RTV
    Linear     = 1, // Source is linear (e.g. R16G16B16A16_FLOAT HDR/linear) -> write linear to sRGB RTV
    Hdr10      = 2, // Source is PQ ST2084 Rec.2020 -> tone-map to SDR linear
    Hud          = 3, // Premultiplied RGBA HUD/panel texture -> linearize RGB, preserve alpha
    SrgbCas      = 4, // sRGB + 5-tap AMD FidelityFX CAS sharpening
    HudMaskBoxes = 5, // Same as Hud, but blanks bottom-left & bottom-right HUDBOXES corners to transparent
    Passthrough  = 6, // Raw RGBA copy with no gamma conversion (for UNORM desktop mirror backbuffer)
};

class D3D12Copy {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    struct Slot {
        Ptr<ID3D12CommandAllocator> allocator;
        Ptr<ID3D12GraphicsCommandList> list;
        Ptr<ID3D12DescriptorHeap> srv;
        Ptr<ID3D12DescriptorHeap> rtv;
        Ptr<ID3D12Resource> scratch;
        uint64_t fence{0};
    };

    Ptr<ID3D12Device> device_;
    Ptr<ID3D12CommandQueue> queue_;
    Ptr<ID3D12Fence> fence_;
    Ptr<ID3D12RootSignature> root_;
    Ptr<ID3D12PipelineState> pso_;
    Ptr<ID3D12PipelineState> psoUnorm_;
    Ptr<ID3D12PipelineState> psoScreen_;
    std::array<Slot, 8> slots_;
    uint64_t serial_{0};

    uint64_t blit_impl(ID3D12Resource* src, ID3D12Resource* dst,
                       D3D12_RESOURCE_STATES srcState, Transfer transfer,
                       float param, const float crop[4], bool makeSnapshot, bool edgeFill = false);

public:
    ~D3D12Copy() { drain(2000); }
    bool initialize(ID3D12Device* device, ID3D12CommandQueue* queue, DXGI_FORMAT dstFormat, std::string& error);
    uint64_t copy(ID3D12Resource* src, ID3D12Resource* dst, D3D12_RESOURCE_STATES srcState,
                  Transfer transfer, float param = 0.0f);
    uint64_t blit_private(ID3D12Resource* src, ID3D12Resource* dst, D3D12_RESOURCE_STATES srcState,
                          Transfer transfer, float param = 0.0f);
    uint64_t blit_region(ID3D12Resource* src, ID3D12Resource* dst, D3D12_RESOURCE_STATES srcState,
                         Transfer transfer, const float crop[4], float param = 0.0f, bool edgeFill = false);
    // Blit a COMMON-state source texture onto a PRESENT-state UNORM swapchain backbuffer via RTV draw.
    uint64_t blit_to_backbuffer(ID3D12Resource* src, ID3D12Resource* bb);
    uint64_t clear_black(ID3D12Resource* dst);
    // WINDOW: clear dst black and draw src onto a quad given by four clip-space corners (TL, TR, BL, BR).
    uint64_t blit_screen(ID3D12Resource* src, ID3D12Resource* dst, D3D12_RESOURCE_STATES srcState,
                         Transfer transfer, float param, const float clip[16]);
    bool screen_ready() const { return psoScreen_ != nullptr; }
    bool slot_free() const {
        return fence_ && fence_->GetCompletedValue() >= slots_[serial_ % slots_.size()].fence;
    }
    bool slots_free(unsigned n) const {
        if (!fence_) return false;
        uint64_t done = fence_->GetCompletedValue();
        for (unsigned i = 0; i < n; ++i) {
            if (done < slots_[(serial_ + i) % slots_.size()].fence) return false;
        }
        return true;
    }
    bool drain(DWORD timeoutMs = 3000);
};

} // namespace bvr::d3d12
