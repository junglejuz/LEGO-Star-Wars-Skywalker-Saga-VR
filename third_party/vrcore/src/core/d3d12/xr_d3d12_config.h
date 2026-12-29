#pragma once
// vrcore D3D12 headset link: the settings and counters it shares with the game (from ACBF common.hpp Settings /
// Telemetry, 2026-12-09). The game fills config() before initialize() and may change it live; stats() is read by
// the game's panel / heartbeat.
#include <atomic>
#include <cstdint>
#include <string>
namespace bvr::d3d12 {
struct XrConfig {
    std::wstring runtime_json;     // per-process XR_RUNTIME_JSON (fake headset), empty = PC's runtime
    std::wstring xrsim_dir;        // per-process BVR_XRSIM_DIR
    float pose_ahead_ms = 0.0f;    // POSEAHEAD (AC6VR)
    bool pace_log = false;
    bool fps_lock_45 = false;      // REPEAT bank: steady half-rate lock
    bool edge_fill = true;         // stretch + blur picture edges over the black border
    bool hud_separate_layer = true;
    bool window_hud_single = true;
    bool hud_room_fixed = true;
    float hud_width_m = 4.2f, hud_distance_m = 3.0f, hud_height_m = 0.0f, hud_lower_split_m = -0.25f;
    float hud_follow_deg = 0.0f;   // hud_room_fixed: re-hang the sheet in front when the head is turned further than this (0 = never)
    bool panel_alpha = false;      // the panel texture has see-through edges (premultiplied alpha)
    float panel_width_m = 0.0f, panel_distance_m = 0.0f;   // the VR panel (0 = built-in: about 1.5 m wide, 1.6 m away); live
    float menu_width_pct = 65.0f;
    bool allow_ofxr_bridge = false;   // LAYERSOFF exception
    // Game callbacks (optional): the eye's tangent span each located frame (ACBF WINDOWFAST), the active lens mode
    // (0 angled, 1 centred, 2 shifted - used to skip the same-orientation shortcut for centred).
    void (*note_eye_span)(float tanLeft, float tanRight) = nullptr;
    int (*lens_mode)() = nullptr;
};
struct XrStats {
    std::atomic<uint32_t> eye_w{0}, eye_h{0};
    std::atomic<uint64_t> repeat_frames{0};
    std::atomic<bool> xr_active{false};
    std::atomic<uint64_t> xr_wait_us_sum{0}, xr_wait_count{0}, xr_wait_us_max{0};   // pace log: time inside xrWaitFrame
    std::atomic<int64_t> xr_period_ns{0};
};
XrConfig& config();
XrStats& stats();
} // namespace bvr::d3d12
