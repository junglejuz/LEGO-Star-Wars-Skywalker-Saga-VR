#pragma once
#ifndef XR_USE_PLATFORM_WIN32
#define XR_USE_PLATFORM_WIN32
#endif
#ifndef XR_USE_GRAPHICS_API_D3D12
#define XR_USE_GRAPHICS_API_D3D12
#endif
#include <windows.h>
#include <d3d12.h>
#include "d3d12_copy.hpp"
#include "vr_math12.hpp"
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace bvr::d3d12 {

struct XrFrameSample {
    XrTime display_time{0};
    XrDuration display_period{0};
    uint64_t serial{0};
    std::array<EyeView, 2> views{};
    bool should_render{false};
    bool recentered{false};
};

class OpenXRD3D12 {
    XrInstance instance_{XR_NULL_HANDLE};
    XrSession session_{XR_NULL_HANDLE};
    XrSpace space_{XR_NULL_HANDLE};
    XrSpace view_space_{XR_NULL_HANDLE};
    XrSystemId system_{XR_NULL_SYSTEM_ID};

    struct Chain {
        XrSwapchain handle{XR_NULL_HANDLE};
        uint32_t width{0}, height{0};
        std::vector<XrSwapchainImageD3D12KHR> images;
    };

    std::array<Chain, 2> eyes_;
    Chain black_;
    Chain hud_;
    Chain hudAlt_;   // WINLIVE: the HUD chain of the other picture size, kept (never destroyed mid-session) for live switching
    Chain hudLow_;
    Chain panel_;
    D3D12Copy copy_;

    XrFrameSample sample_{};
    bool ready_{false}, running_{false}, begun_{false}, lost_{false};
    bool black_ready_{false};
    bool eyes_valid_[2]{false, false};
    std::array<EyeView, 2> submitted_views_{};
    WindowSeat window_{};            // WINDOW: valid = draw the eyes onto the 3D screen this frame
    uint64_t window_frames_{0};
    int window_hud_mode_{-1};        // WINDOWHUDSINGLE: last logged HUD layer mode (log once per change)
    bool hud_valid_{false}, hud_low_valid_{false}, hud_placed_{false};
    XrPosef hud_pose_{{0, 0, 0, 1}, {0, 0, -3.0f}};
    XrVector3f hud_anchor_head_{0, 0, 0};
    bool panel_valid_{false}, panel_placed_{false};
    XrPosef panel_pose_{{0, 0, 0, 1}, {0, 0, -1.6f}};
    XrVector3f panel_anchor_head_{0, 0, 0};
  float panel_placed_dist_ = 0.0f;
    bool preview_valid_{false}, preview_placed_{false};
    float preview_aspect_{16.0f / 9.0f};
    XrPosef preview_pose_{{0, 0, 0, 1}, {0, 0, -2.8f}};
    XrVector3f preview_anchor_head_{0, 0, 0};

    uint64_t serial_{0};
    XrDuration min_period_{0};
    bool use_stage_{false};
    bool recenter_pending_{false};
    XrTime recenter_at_{0};
    bool has_prev_head_{false};
    XrPosef prev_head_pose_{{0, 0, 0, 1}, {0, 0, 0}};
    uint64_t prev_head_us_{0};
    std::mutex locate_mutex_;
    XrTime last_display_time_{0};
    XrDuration last_display_period_{0};
    XrTime last_locate_target_time_{0};
    uint64_t last_locate_us_{0};
    // Batman City / ac4vr REPEAT: bank last submitted stereo layers for steady half-rate lock (fps_lock_45)
    struct RepeatBank {
        bool valid{false};
        XrTime last_new_display_time{0};
        XrCompositionLayerProjection proj{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        std::array<XrCompositionLayerProjectionView, 2> pv{
            {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}}};
        std::array<XrCompositionLayerQuad, 6> hudQuads{};
        uint32_t hudQuadCount{0};
        XrCompositionLayerQuad panelQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
        bool hasPanel{false};
    };
    RepeatBank repeat_{};
    std::string error_;
    std::string runtime_name_;

    bool xr_ok(XrResult r, const char* stage);
    bool poll_events();
    bool ensure_chain(Chain& c, uint32_t w, uint32_t h, const char* label);
    bool ensure_black_backdrop();

public:
    ~OpenXRD3D12();
    bool initialize(ID3D12Device* device, ID3D12CommandQueue* queue, float resScale, bool steamvrStageSpace);
    void shutdown();

    std::optional<XrFrameSample> begin_frame();
    // RECON pacing (recon-one-eye-per-tick-pacing): locate render pose at newest_waited_display_time + 2*period
    // during prepare, then wait + begin + submit on the Present thread.
    bool locate_for_prepare(EyeView outViews[2], XrTime& outPredTime, uint64_t& outSerial);
    std::optional<XrFrameSample> wait_and_begin_for_recon();
    // Thread-safe live predicted pose locate at Pass 0 start (eliminates multi-frame stale pose jitter!).
    bool locate_now(EyeView outViews[2], uint64_t& outSerial);

    // Submit stereo eye pair (+ optional HUD texture + optional ImGui VR panel texture).
    // Never ends a frame with 0 layers once valid (NOBLANK, VR_ESSENTIALS §4).
    // WINDOW: set before each submit_stereo (nullptr = full surround).
    void set_window(const WindowSeat* seat) { if (seat) window_ = *seat; else window_.valid = false; }
    uint64_t window_frames() const { return window_frames_; }
    bool submit_stereo(ID3D12Resource* const eyeTex[2], const EyeView eyeViews[2], Transfer transfer,
                       float transferParam, ID3D12Resource* hudTex, ID3D12Resource* panelTex);

    // Submit flat screen (menus / loading / 3D off) over full-FOV black projection backdrop (SCREENPAD).
    bool submit_flat(ID3D12Resource* flatTex, Transfer transfer, ID3D12Resource* panelTex);

    bool cancel_frame();
    bool blit_desktop_mirror(ID3D12Resource* srcCommon, ID3D12Resource* bbPresent) {
        return copy_.blit_to_backbuffer(srcCommon, bbPresent) != 0;
    }
    void reset_hud_placement() { hud_placed_ = false; }
    void reset_panel_placement() { panel_placed_ = false; }
    void reset_preview_placement() { preview_placed_ = false; }

    bool ready() const { return ready_ && !lost_; }
    bool running() const { return running_ && !lost_; }
    bool lost() const { return lost_; }
    uint32_t eye_width() const { return eyes_[0].width; }
    uint32_t eye_height() const { return eyes_[0].height; }
    const std::string& error() const { return error_; }
    const std::string& runtime_name() const { return runtime_name_; }
    XrDuration min_period() const { return min_period_; }
};

} // namespace bvr::d3d12
