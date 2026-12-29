#include "xr_d3d12.hpp"
#include "xr_d3d12_config.h"
#include "core/util/log.h"
#include "game/game_api.h"
#include "core/util/xr_layers.h"
namespace {
uint64_t now_us() { ULONGLONG t100ns = 0; QueryUnbiasedInterruptTime(&t100ns); return static_cast<uint64_t>(t100ns / 10ULL); }
}
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace bvr::d3d12 {

OpenXRD3D12::~OpenXRD3D12() { shutdown(); }

bool OpenXRD3D12::xr_ok(XrResult r, const char *stage) {
  if (XR_SUCCEEDED(r))
    return true;
  char buf[160];
  sprintf_s(buf, "%s: XrResult %d", stage, static_cast<int>(r));
  error_ = buf;
  BVR_LOG("[XR] ERROR %s", buf);
  if (r == XR_ERROR_SESSION_LOST || r == XR_ERROR_INSTANCE_LOST)
    lost_ = true;
  return false;
}

bool OpenXRD3D12::ensure_chain(Chain &c, uint32_t w, uint32_t h,
                               const char *label) {
  if (w == 0 || h == 0)
    return false;
  if (c.handle && c.width == w && c.height == h)
    return true;
  if (c.handle) {
    repeat_.valid = false;
    xrDestroySwapchain(c.handle);
    c = {};
  }
  XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
  ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
  ci.format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
  ci.sampleCount = 1;
  ci.width = w;
  ci.height = h;
  ci.faceCount = 1;
  ci.arraySize = 1;
  ci.mipCount = 1;
  if (!xr_ok(xrCreateSwapchain(session_, &ci, &c.handle), label))
    return false;
  uint32_t n = 0;
  if (!xr_ok(xrEnumerateSwapchainImages(c.handle, 0, &n, nullptr), label))
    return false;
  c.images.resize(n, {XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
  if (!xr_ok(
          xrEnumerateSwapchainImages(
              c.handle, n, &n,
              reinterpret_cast<XrSwapchainImageBaseHeader *>(c.images.data())),
          label)) {
    xrDestroySwapchain(c.handle);
    c = {};
    return false;
  }
  c.width = w;
  c.height = h;
  return true;
}

bool OpenXRD3D12::initialize(ID3D12Device *device, ID3D12CommandQueue *queue,
                             float resScale, bool steamvrStageSpace) {
  if (instance_ || !device || !queue)
    return false;

  // Per-process fake headset or real headset override before OpenXR loader
  // initializes
  if (!config().runtime_json.empty()) {
    SetEnvironmentVariableW(L"XR_RUNTIME_JSON",
                            config().runtime_json.c_str());
    if (!config().xrsim_dir.empty()) {
      SetEnvironmentVariableW(L"BVR_XRSIM_DIR", config().xrsim_dir.c_str());
    }
    BVR_LOG("[XR] Per-process XR_RUNTIME_JSON set (sim mode)");
  }
  bvr::xrlayers::disable_foreign(config().allow_ofxr_bridge);

  uint32_t extCount = 0;
  if (!xr_ok(xrEnumerateInstanceExtensionProperties(nullptr, 0, &extCount,
                                                    nullptr),
             "EnumerateExtensions"))
    return false;
  std::vector<XrExtensionProperties> exts(extCount,
                                          {XR_TYPE_EXTENSION_PROPERTIES});
  if (!xr_ok(xrEnumerateInstanceExtensionProperties(nullptr, extCount,
                                                    &extCount, exts.data()),
             "ReadExtensions"))
    return false;

  bool hasD3D12 = false;
  for (const auto &e : exts) {
    if (std::strcmp(e.extensionName, XR_KHR_D3D12_ENABLE_EXTENSION_NAME) == 0)
      hasD3D12 = true;
  }
  if (!hasD3D12) {
    error_ = "Runtime lacks XR_KHR_D3D12_enable";
    return false;
  }

  const char *extNames[] = {XR_KHR_D3D12_ENABLE_EXTENSION_NAME};
  XrInstanceCreateInfo ici{XR_TYPE_INSTANCE_CREATE_INFO};
  strncpy_s(ici.applicationInfo.applicationName, bvr::game::hooks().app_name, _TRUNCATE);
  ici.applicationInfo.apiVersion = XR_API_VERSION_1_0;
  ici.enabledExtensionCount = 1;
  ici.enabledExtensionNames = extNames;
  if (!xr_ok(xrCreateInstance(&ici, &instance_), "CreateInstance"))
    return false;

  XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES};
  if (XR_SUCCEEDED(xrGetInstanceProperties(instance_, &ip))) {
    runtime_name_ = ip.runtimeName;
    BVR_LOG("[XR] Connected runtime: %s", runtime_name_.c_str());
  }

  XrSystemGetInfo sgi{XR_TYPE_SYSTEM_GET_INFO};
  sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
  if (!xr_ok(xrGetSystem(instance_, &sgi, &system_), "GetSystem"))
    return false;

  PFN_xrGetD3D12GraphicsRequirementsKHR reqFn = nullptr;
  if (!xr_ok(
          xrGetInstanceProcAddr(instance_, "xrGetD3D12GraphicsRequirementsKHR",
                                reinterpret_cast<PFN_xrVoidFunction *>(&reqFn)),
          "GetReqFn"))
    return false;
  XrGraphicsRequirementsD3D12KHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR};
  if (!xr_ok(reqFn(instance_, system_, &req), "GetD3D12GraphicsRequirements"))
    return false;

  XrGraphicsBindingD3D12KHR bind{XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};
  bind.device = device;
  bind.queue = queue;
  XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
  sci.next = &bind;
  sci.systemId = system_;
  if (!xr_ok(xrCreateSession(instance_, &sci, &session_), "CreateSession"))
    return false;

  // SteamVR seated universe rolls LOCAL space 180 deg on JJ's PC -> use STAGE
  // space under SteamVR (VR_ESSENTIALS §11)
  bool useStage =
      steamvrStageSpace || (runtime_name_.find("SteamVR") != std::string::npos);
  use_stage_ = useStage;
  XrReferenceSpaceCreateInfo rsci{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
  rsci.referenceSpaceType =
      useStage ? XR_REFERENCE_SPACE_TYPE_STAGE : XR_REFERENCE_SPACE_TYPE_LOCAL;
  rsci.poseInReferenceSpace.orientation = {0, 0, 0, 1};
  if (!xr_ok(xrCreateReferenceSpace(session_, &rsci, &space_),
             "CreateRefSpace")) {
    rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    use_stage_ = false;
    if (!xr_ok(xrCreateReferenceSpace(session_, &rsci, &space_),
               "CreateLocalSpaceFallback"))
      return false;
  }
  rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
  if (XR_FAILED(xrCreateReferenceSpace(session_, &rsci, &view_space_)))
    view_space_ = XR_NULL_HANDLE;

  uint32_t vcnt = 0;
  if (!xr_ok(xrEnumerateViewConfigurationViews(
                 instance_, system_, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                 0, &vcnt, nullptr),
             "EnumViews") ||
      vcnt != 2) {
    error_ = "Expected 2 stereo views";
    return false;
  }
  std::array<XrViewConfigurationView, 2> views{
      {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}}};
  if (!xr_ok(xrEnumerateViewConfigurationViews(
                 instance_, system_, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                 2, &vcnt, views.data()),
             "ReadViews"))
    return false;

  const float sc = std::clamp(resScale, 0.5f, 1.8f);
  for (int i = 0; i < 2; ++i) {
    uint32_t ew = std::clamp(static_cast<uint32_t>(std::ceil(
                                 views[i].recommendedImageRectWidth * sc)),
                             256u, views[i].maxImageRectWidth);
    uint32_t eh = std::clamp(static_cast<uint32_t>(std::ceil(
                                 views[i].recommendedImageRectHeight * sc)),
                             256u, views[i].maxImageRectHeight);
    ew = (ew + 1u) & ~1u;
    eh = (eh + 1u) & ~1u;
    if (!ensure_chain(eyes_[i], ew, eh, "CreateEyeSwapchain"))
      return false;
  }
  stats().eye_w.store(eyes_[0].width);
  stats().eye_h.store(eyes_[0].height);

  if (!copy_.initialize(device, queue, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                        error_)) {
    BVR_LOG("[XR] D3D12Copy init failed: %s", error_.c_str());
    return false;
  }

  ready_ = true;
  stats().xr_active.store(true);
  BVR_LOG("[XR] Initialized D3D12 OpenXR session: eyes %ux%u (recommended %ux%u, "
      "scale %.2f, space=%s)",
      eyes_[0].width, eyes_[0].height, views[0].recommendedImageRectWidth,
      views[0].recommendedImageRectHeight, sc, useStage ? "STAGE" : "LOCAL");
  return true;
}

void OpenXRD3D12::shutdown() {
  if (!instance_)
    return;
  copy_.drain(2000);
  if (begun_)
    cancel_frame();
  auto destroy = [](Chain &c) {
    if (c.handle) {
      xrDestroySwapchain(c.handle);
      c = {};
    }
  };
  destroy(eyes_[0]);
  destroy(eyes_[1]);
  destroy(black_);
  destroy(hud_);
  destroy(hudAlt_);
  destroy(hudLow_);
  destroy(panel_);
  if (view_space_) {
    xrDestroySpace(view_space_);
    view_space_ = XR_NULL_HANDLE;
  }
  if (space_) {
    xrDestroySpace(space_);
    space_ = XR_NULL_HANDLE;
  }
  if (session_) {
    xrDestroySession(session_);
    session_ = XR_NULL_HANDLE;
  }
  if (instance_) {
    xrDestroyInstance(instance_);
    instance_ = XR_NULL_HANDLE;
  }
  ready_ = running_ = begun_ = false;
  // a link started again after a lost session (ACVVR audit 2026-12-22) must not inherit anything from the old one
  lost_ = black_ready_ = recenter_pending_ = has_prev_head_ = false;
  hud_placed_ = preview_placed_ = panel_placed_ = false;
  repeat_.valid = false;
  min_period_ = 0;
  {
    std::lock_guard<std::mutex> lk(locate_mutex_);
    last_display_time_ = 0;
    last_locate_target_time_ = 0;
  }
  stats().xr_active.store(false);
}

bool OpenXRD3D12::poll_events() {
  XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
  XrResult r;
  while ((r = xrPollEvent(instance_, &ev)) == XR_SUCCESS) {
    if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING)
      lost_ = true;
    if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
      auto &st = reinterpret_cast<XrEventDataSessionStateChanged &>(ev);
      if (st.session == session_) {
        if (st.state == XR_SESSION_STATE_READY && !running_) {
          XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
          bi.primaryViewConfigurationType =
              XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
          running_ = xr_ok(xrBeginSession(session_, &bi), "BeginSession");
          BVR_LOG("[XR] Session READY -> running=%d", (int)running_);
        } else if (st.state == XR_SESSION_STATE_STOPPING) {
          if (begun_)
            cancel_frame();
          xrEndSession(session_);
          running_ = false;
        } else if (st.state == XR_SESSION_STATE_EXITING ||
                   st.state == XR_SESSION_STATE_LOSS_PENDING) {
          lost_ = true;
          running_ = false;
        }
      }
    } else if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
      // Quest Meta button recenter (ac4vr METARECENTRE): runtime resets LOCAL
      // space and announces changeTime here. Re-anchor HUD/menus/panel and game
      // heading once displayTime >= changeTime!
      auto &rsc =
          reinterpret_cast<XrEventDataReferenceSpaceChangePending &>(ev);
      const XrReferenceSpaceType ourSpace = use_stage_
                                                ? XR_REFERENCE_SPACE_TYPE_STAGE
                                                : XR_REFERENCE_SPACE_TYPE_LOCAL;
      BVR_LOG("[XR] ReferenceSpaceChangePending (space=%d our=%d poseValid=%d) -> "
          "scheduling recenter",
          static_cast<int>(rsc.referenceSpaceType), static_cast<int>(ourSpace),
          rsc.poseValid ? 1 : 0);
      if (rsc.referenceSpaceType == ourSpace) {
        recenter_at_ = rsc.changeTime;
        recenter_pending_ = true;
      }
    }
    ev = {XR_TYPE_EVENT_DATA_BUFFER};
  }
  return running_ && !lost_;
}

std::optional<XrFrameSample> OpenXRD3D12::begin_frame() {
  if (!ready_ || !session_ || begun_ || lost_)
    return {};
  if (!poll_events())
    return {};

  XrFrameWaitInfo wi{XR_TYPE_FRAME_WAIT_INFO};
  XrFrameState fs{XR_TYPE_FRAME_STATE};
  const uint64_t waitT0 = now_us();
  if (!xr_ok(xrWaitFrame(session_, &wi, &fs), "WaitFrame"))
    return {};
  {
    // T1 pace log: how long the game's Present thread sat inside xrWaitFrame.
    const uint64_t w = now_us() - waitT0;
    auto &t = stats();
    t.xr_wait_us_sum.fetch_add(w);
    t.xr_wait_count.fetch_add(1);
    uint64_t prevMax = t.xr_wait_us_max.load();
    while (w > prevMax && !t.xr_wait_us_max.compare_exchange_weak(prevMax, w)) {
    }
    t.xr_period_ns.store(fs.predictedDisplayPeriod);
  }

  if (fs.predictedDisplayPeriod > 0 &&
      (min_period_ == 0 || fs.predictedDisplayPeriod < min_period_)) {
    min_period_ = fs.predictedDisplayPeriod;
  }

  // Batman City / ac4vr REPEAT (VR_ESSENTIALS §4): when Steady Half-Rate Lock
  // (fps_lock_45) is enabled, re-submit the banked stereo layers on intermediate
  // refreshes so Quest ATW / VD SSW runs at exact half-rate with zero 2/3-vsync judder!
  if (config().fps_lock_45 && min_period_ > 0 && repeat_.valid &&
      repeat_.last_new_display_time > 0 && fs.shouldRender == XR_TRUE) {
    const XrTime due =
        repeat_.last_new_display_time + 2 * min_period_ - (min_period_ / 2);
    int repeats = 0;
    while (fs.predictedDisplayTime < due && repeats < 2) {
      XrFrameBeginInfo rbi{XR_TYPE_FRAME_BEGIN_INFO};
      if (XR_FAILED(xrBeginFrame(session_, &rbi)))
        break;
      const XrCompositionLayerBaseHeader *rlayers[10]{};
      uint32_t rcount = 0;
      repeat_.proj.views = repeat_.pv.data();
      rlayers[rcount++] =
          reinterpret_cast<const XrCompositionLayerBaseHeader *>(&repeat_.proj);
      for (uint32_t hi = 0; hi < repeat_.hudQuadCount && hi < 6; ++hi) {
        rlayers[rcount++] =
            reinterpret_cast<const XrCompositionLayerBaseHeader *>(
                &repeat_.hudQuads[hi]);
      }
      if (repeat_.hasPanel) {
        rlayers[rcount++] =
            reinterpret_cast<const XrCompositionLayerBaseHeader *>(
                &repeat_.panelQuad);
      }
      XrFrameEndInfo rei{XR_TYPE_FRAME_END_INFO};
      rei.displayTime = fs.predictedDisplayTime;
      rei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
      rei.layerCount = rcount;
      rei.layers = rlayers;
      if (XR_FAILED(xrEndFrame(session_, &rei))) {
        repeat_.valid = false;
        break;
      }
      ++repeats;
      stats().repeat_frames.fetch_add(1);
      fs = {XR_TYPE_FRAME_STATE};
      if (!xr_ok(xrWaitFrame(session_, &wi, &fs), "WaitRepeatFrame"))
        return {};
    }
  }

  XrFrameBeginInfo bi{XR_TYPE_FRAME_BEGIN_INFO};
  if (!xr_ok(xrBeginFrame(session_, &bi), "BeginFrame"))
    return {};

  begun_ = true;
  sample_ = {};
  sample_.display_time = fs.predictedDisplayTime;
  sample_.display_period = fs.predictedDisplayPeriod;
  sample_.serial = ++serial_;
  sample_.should_render = (fs.shouldRender == XR_TRUE);

  if (recenter_pending_ && fs.predictedDisplayTime >= recenter_at_) {
    recenter_pending_ = false;
    hud_placed_ = false;
    preview_placed_ = false;
    panel_placed_ = false;
    has_prev_head_ = false;
    sample_.recentered = true;
    BVR_LOG("[XR] Meta-button runtime recenter applied (changeTime reached) -> "
        "re-anchoring view, HUD & menus");
  }

  if (sample_.should_render) {
    XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
    li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    // T7 POSEAHEAD (2026-11-26, after AC6VR): each picture reaches the headset ~one pair later than
    // predictedDisplayTime assumes (T2: poseoff -1), so the runtime reprojects ~25 ms of head motion and
    // fast turns expose black edges. Locating the render pose further ahead shrinks that gap. The pose we
    // submit is the same located pose, so reprojection stays exact whatever the prediction error.
    li.displayTime = fs.predictedDisplayTime +
                     static_cast<XrTime>(config().pose_ahead_ms * 1.0e6f);
    li.space = space_;
    XrViewState vs{XR_TYPE_VIEW_STATE};
    uint32_t cnt = 0;
    std::array<XrView, 2> xvs{{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};
    const XrViewStateFlags need =
        XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
    if (xr_ok(xrLocateViews(session_, &li, &vs, 2, &cnt, xvs.data()),
              "LocateViews") &&
        cnt == 2 && (vs.viewStateFlags & need) == need) {
      for (int i = 0; i < 2; ++i) {
        sample_.views[i].pose = xvs[i].pose;
        sample_.views[i].fov = xvs[i].fov;
        if (i == 0 && config().note_eye_span) config().note_eye_span(std::tan(xvs[0].fov.angleLeft), std::tan(xvs[0].fov.angleRight));   // WINDOWFAST
      }
      // T7 probe: does the runtime honour the far-ahead prediction? Compare with the pose at the
      // plain predictedDisplayTime; log the angle between them every ~2 s while pace_log is on.
      if (config().pace_log && config().pose_ahead_ms > 0.5f) {
        static uint64_t s_lastAheadLogUs = 0;
        const uint64_t nUs = now_us();
        if (nUs - s_lastAheadLogUs > 2000000ULL) {
          s_lastAheadLogUs = nUs;
          XrViewLocateInfo l0 = li;
          l0.displayTime = fs.predictedDisplayTime;
          XrViewState vs0{XR_TYPE_VIEW_STATE};
          uint32_t c0 = 0;
          std::array<XrView, 2> x0{{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};
          if (XR_SUCCEEDED(xrLocateViews(session_, &l0, &vs0, 2, &c0, x0.data())) && c0 == 2) {
            const auto &qa = xvs[0].pose.orientation, &qb = x0[0].pose.orientation;
            const float dot = std::fabs(qa.x * qb.x + qa.y * qb.y + qa.z * qb.z + qa.w * qb.w);
            BVR_LOG("[pose-ahead] ahead=%.0fms angle(ahead vs plain)=%.2f deg",
                config().pose_ahead_ms,
                2.0f * std::acos((std::min)(1.0f, dot)) * 57.2957795f);
          }
        }
      }
      {
        std::lock_guard<std::mutex> lk(locate_mutex_);
        last_display_time_ = fs.predictedDisplayTime;
        if (fs.predictedDisplayPeriod > 0) last_display_period_ = fs.predictedDisplayPeriod;
        last_locate_us_ = now_us();
      }
      // Fallback sudden head-jump detector (ac4vr openxr_runtime.cpp): catches
      // silent VD recenter if a Quest Meta-button recenter shifts LOCAL space
      // without an event!
      XrPosef curHead{};
      curHead.orientation = xvs[0].pose.orientation;
      curHead.position = {
          (xvs[0].pose.position.x + xvs[1].pose.position.x) * 0.5f,
          (xvs[0].pose.position.y + xvs[1].pose.position.y) * 0.5f,
          (xvs[0].pose.position.z + xvs[1].pose.position.z) * 0.5f};
      const uint64_t nowUs = now_us();
      if (has_prev_head_ && !sample_.recentered &&
          (nowUs - prev_head_us_) < 500000ULL) {
        const auto &a = prev_head_pose_.orientation;
        const auto &b = curHead.orientation;
        const float dot =
            std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
        const float dx = curHead.position.x - prev_head_pose_.position.x;
        const float dy = curHead.position.y - prev_head_pose_.position.y;
        const float dz = curHead.position.z - prev_head_pose_.position.z;
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (dot < 0.85f || d2 > 0.36f) {
          hud_placed_ = false;
          preview_placed_ = false;
          panel_placed_ = false;
          sample_.recentered = true;
          BVR_LOG("[XR] Sudden head jump (%.0f deg / %.2f m) -> treated as "
              "Meta-button runtime recenter",
              2.0f * std::acos((std::min)(1.0f, dot)) * 57.2957795f,
              std::sqrt(d2));
        }
      }
      prev_head_pose_ = curHead;
      prev_head_us_ = nowUs;
      has_prev_head_ = true;
    } else {
      sample_.should_render = false;
    }
  }
  return sample_;
}

bool OpenXRD3D12::locate_for_prepare(EyeView outViews[2], XrTime &outPredTime, uint64_t &outSerial) {
  if (!ready_ || !running_ || lost_ || !session_ || !space_)
    return false;
  XrTime targetTime = 0;
  {
    std::lock_guard<std::mutex> lk(locate_mutex_);
    if (last_display_time_ <= 0)
      return false;
    const XrDuration period = last_display_period_ > 0 ? last_display_period_
                            : (min_period_ > 0 ? min_period_ : 11111111LL);
    // Render pose for newest waited display time + 2 display periods (recon-one-eye-per-tick-pacing)
    targetTime = last_display_time_ + period * 2LL;
    if (last_locate_target_time_ > 0 && targetTime < last_locate_target_time_) {
      targetTime = last_locate_target_time_;
    }
    last_locate_target_time_ = targetTime;
  }
  XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
  li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
  li.displayTime = targetTime;
  li.space = space_;
  XrViewState vs{XR_TYPE_VIEW_STATE};
  uint32_t cnt = 0;
  std::array<XrView, 2> xvs{{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};
  const XrViewStateFlags need =
      XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
  if (XR_FAILED(xrLocateViews(session_, &li, &vs, 2, &cnt, xvs.data())) ||
      cnt != 2 || (vs.viewStateFlags & need) != need) {
    return false;
  }
  for (int i = 0; i < 2; ++i) {
    outViews[i].pose = xvs[i].pose;
    outViews[i].fov = xvs[i].fov;
  }
  outPredTime = targetTime;
  outSerial = serial_;
  return true;
}

std::optional<XrFrameSample> OpenXRD3D12::wait_and_begin_for_recon() {
  if (begun_) {
    // Already begun (e.g. mode just switched from Route C): finish or use current sample
    return sample_;
  }
  return begin_frame();
}

bool OpenXRD3D12::locate_now(EyeView outViews[2], uint64_t &outSerial) {
  if (!ready_ || !running_ || lost_ || !session_ || !space_)
    return false;
  XrTime targetTime = 0;
  {
    std::lock_guard<std::mutex> lk(locate_mutex_);
    if (last_display_time_ <= 0)
      return false;
    const uint64_t nowUs = now_us();
    const uint64_t deltaUs =
        (nowUs >= last_locate_us_) ? (nowUs - last_locate_us_) : 0ULL;
    const uint64_t clampedUs = (std::min)(deltaUs, 50000ULL);
    targetTime = last_display_time_ + static_cast<XrTime>(clampedUs * 1000ULL);
    // Guarantee strict monotonicity so targetTime never steps backwards when xrWaitFrame refreshes last_display_time_!
    if (last_locate_target_time_ > 0 && targetTime <= last_locate_target_time_) {
      targetTime = last_locate_target_time_ + 1000000LL;
    }
    const XrTime maxAhead = last_display_time_ + 60000000LL;
    if (targetTime > maxAhead) {
      targetTime = maxAhead;
    }
    last_locate_target_time_ = targetTime;
  }
  XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
  li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
  li.displayTime = targetTime;
  li.space = space_;
  XrViewState vs{XR_TYPE_VIEW_STATE};
  uint32_t cnt = 0;
  std::array<XrView, 2> xvs{{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};
  const XrViewStateFlags need =
      XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
  if (XR_FAILED(xrLocateViews(session_, &li, &vs, 2, &cnt, xvs.data())) ||
      cnt != 2 || (vs.viewStateFlags & need) != need) {
    return false;
  }
  for (int i = 0; i < 2; ++i) {
    outViews[i].pose = xvs[i].pose;
    outViews[i].fov = xvs[i].fov;
  }
  outSerial = serial_;
  return true;
}

bool OpenXRD3D12::ensure_black_backdrop() {
  if (black_ready_ && black_.handle)
    return true;
  if (!ensure_chain(black_, 256, 256, "CreateBlackChain"))
    return false;
  uint32_t idx = 0;
  XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
  if (!xr_ok(xrAcquireSwapchainImage(black_.handle, &ai, &idx), "AcquireBlack"))
    return false;
  XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
  wi.timeout = XR_INFINITE_DURATION;
  bool ok = xr_ok(xrWaitSwapchainImage(black_.handle, &wi), "WaitBlack");
  uint64_t f = ok ? copy_.clear_black(black_.images[idx].texture) : 0;
  XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
  xrReleaseSwapchainImage(black_.handle, &ri);
  black_ready_ = (f != 0);
  return black_ready_;
}

// HUD follow: the head's heading is further than `deg` from the hung sheet's heading.
static bool hud_turned_away(const XrQuaternionf &head, const XrQuaternionf &sheet, float deg) {
  auto yaw = [](const XrQuaternionf &q) {
    const Vec4 f = mat4_mul_v4(mat4_from_quat_pos(q, {0, 0, 0}), {0, 0, -1, 0});
    return std::atan2(-f.x, -f.z);
  };
  const float d = std::remainder(yaw(head) - yaw(sheet), 6.2831853f);
  return std::fabs(d) > deg * 0.0174532925f;
}

bool OpenXRD3D12::submit_stereo(ID3D12Resource *const eyeTex[2],
                                const EyeView eyeViews[2], Transfer transfer,
                                float transferParam, ID3D12Resource *hudTex,
                                ID3D12Resource *panelTex) {
  if (!begun_)
    return false;
  if (!sample_.should_render)
    return cancel_frame();

  // both eyes or neither: when the graphics card is behind, one eye alone would keep its old picture (ACVVR audit 2026-12-22)
  for (int w = 0; w < 20 && !copy_.slots_free(2); ++w)
    Sleep(1);
  for (int i = 0; i < 2; ++i) {
    if (!eyeTex[i])
      continue;
    if (!copy_.slot_free())
      continue;
    uint32_t idx = 0;
    XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (!xr_ok(xrAcquireSwapchainImage(eyes_[i].handle, &ai, &idx),
               "AcquireEye")) {
      cancel_frame();
      return false;
    }
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = XR_INFINITE_DURATION;
    if (!xr_ok(xrWaitSwapchainImage(eyes_[i].handle, &wi), "WaitEye")) {
      lost_ = true;
      cancel_frame();
      return false;
    }
    // WINDOW (AC4VR port): the eye picture (rendered from the fixed seat through the screen frame) is drawn on
    // the 16:9 screen as the REAL located eye sees it; the layer then declares the located view.
    const bool win = window_.valid && copy_.screen_ready();
    uint64_t f = 0;
    XrFovf submitFov = win ? sample_.views[i].fov : eyeViews[i].fov;
    if (win) {
      Vec3 c[4];
      float clip[16];
      window_.corners(c);
      WindowSeat::clip_corners(sample_.views[i], c, clip);
      f = copy_.blit_screen(eyeTex[i], eyes_[i].images[idx].texture,
                            D3D12_RESOURCE_STATE_COMMON, transfer, transferParam, clip);
    } else {
      // GOTGVR CropToHeadset + EdgeFill (both Route C & Recon): when rendered FOV and headset FOV share
      // orientation (Centred or Shifted, not turned Angled Eyes), map headset FOV into rendered UV so
      // wider rendered frames crop cleanly to the headset's own angles and any narrower edge stretches smoothly
      // with EdgeFill instead of black!
      const XrFovf &rf = eyeViews[i].fov;
      const XrFovf &hf = sample_.views[i].fov;
      const auto &rp = eyeViews[i].pose.orientation;
      const auto &hp = sample_.views[i].pose.orientation;
      const float qdot = std::fabs(rp.x * hp.x + rp.y * hp.y + rp.z * hp.z + rp.w * hp.w);
      const bool sameOrient = (qdot > 0.999f) && ((config().lens_mode ? config().lens_mode() : 0) != 1);
      const float rl = std::tan(rf.angleLeft), rr = std::tan(rf.angleRight);
      const float ru = std::tan(rf.angleUp), rd = std::tan(rf.angleDown);
      const float hl = std::tan(hf.angleLeft), hr = std::tan(hf.angleRight);
      const float hu = std::tan(hf.angleUp), hd = std::tan(hf.angleDown);
      const bool needMap = sameOrient && (rr - rl > 0.05f) && (ru - rd > 0.05f) &&
                           (std::fabs(hl - rl) > 1e-3f || std::fabs(hr - rr) > 1e-3f ||
                            std::fabs(hu - ru) > 1e-3f || std::fabs(hd - rd) > 1e-3f);
      if (needMap) {
        const float u0 = (hl - rl) / (rr - rl);
        const float u1 = (hr - rl) / (rr - rl);
        const float v0 = (ru - hu) / (ru - rd);
        const float v1 = (ru - hd) / (ru - rd);
        const float crop[4] = {u0, v0, u1 - u0, v1 - v0};
        f = copy_.blit_region(eyeTex[i], eyes_[i].images[idx].texture,
                              D3D12_RESOURCE_STATE_COMMON, transfer, crop,
                              transferParam, config().edge_fill);
        submitFov = hf;
      } else {
        const float full[4] = {0.0f, 0.0f, 1.0f, 1.0f};
        f = copy_.blit_region(eyeTex[i], eyes_[i].images[idx].texture,
                              D3D12_RESOURCE_STATE_COMMON, transfer, full,
                              transferParam, config().edge_fill);
      }
    }
    XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    if (!xr_ok(xrReleaseSwapchainImage(eyes_[i].handle, &ri), "ReleaseEye")) {
      cancel_frame();
      return false;
    }
    if (f != 0) {
      submitted_views_[i] = win ? sample_.views[i] : eyeViews[i];
      submitted_views_[i].fov = submitFov;
      eyes_valid_[i] = true;
      if (win && i == 1 && (window_frames_++ % 900) == 0)
        BVR_LOG("[window] screen drawn in the eyes (%llu frames): %.2f m wide at %.2f m",
            static_cast<unsigned long long>(window_frames_), window_.width, window_.dist);
    }
  }

  if (!eyes_valid_[0] || !eyes_valid_[1]) {
    // NOBLANK (VR_ESSENTIALS §4): submit black backdrop if no stereo frame
    // ready yet
    if (ensure_black_backdrop()) {
      return submit_flat(nullptr, Transfer::Srgb, panelTex);
    }
    return cancel_frame();
  }

  const XrCompositionLayerBaseHeader *layers[12]{};
  uint32_t layerCount = 0;

  XrCompositionLayerProjection projLayer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
  projLayer.space = space_;
  std::array<XrCompositionLayerProjectionView, 2> pv{
      {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
       {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}}};
  for (int i = 0; i < 2; ++i) {
    pv[i].pose = submitted_views_[i].pose;
    pv[i].fov = submitted_views_[i].fov;
    pv[i].subImage.swapchain = eyes_[i].handle;
    pv[i].subImage.imageRect = {{0, 0},
                                {static_cast<int32_t>(eyes_[i].width),
                                 static_cast<int32_t>(eyes_[i].height)}};
  }
  projLayer.viewCount = 2;
  projLayer.views = pv.data();
  layers[layerCount++] =
      reinterpret_cast<const XrCompositionLayerBaseHeader *>(&projLayer);

  const auto &lPose = sample_.views[0].pose;
  const auto &rPose = sample_.views[1].pose;
  const XrVector3f mid{(lPose.position.x + rPose.position.x) * 0.5f,
                       (lPose.position.y + rPose.position.y) * 0.5f,
                       (lPose.position.z + rPose.position.z) * 0.5f};

  // Room-fixed per-eye shifted 16:9 HUD quads + ac4vr HUDBOXES bottom-corner
  // vertical shift! (VR_HUD_GUIDE §1: Virtual Desktop draws quads from head
  // center, so shifting each eye's quad by -(eye - mid) gives true convergence
  // depth!)
  std::array<XrCompositionLayerQuad, 6> hudQuads{
      {{XR_TYPE_COMPOSITION_LAYER_QUAD},
       {XR_TYPE_COMPOSITION_LAYER_QUAD},
       {XR_TYPE_COMPOSITION_LAYER_QUAD},
       {XR_TYPE_COMPOSITION_LAYER_QUAD},
       {XR_TYPE_COMPOSITION_LAYER_QUAD},
       {XR_TYPE_COMPOSITION_LAYER_QUAD}}};
  const float splitM = config().hud_lower_split_m;
  const bool winHud = window_.valid;   // WINDOWHUD: HUD on the screen, no corner boxes
  const bool splitCorners = !winHud && (std::fabs(splitM) > 0.01f);
  if (hudTex && config().hud_separate_layer &&
      copy_.slots_free(splitCorners ? 2u : 1u)) {
    const auto d = hudTex->GetDesc();
    const uint32_t hw = static_cast<uint32_t>(d.Width);
    const uint32_t hh = d.Height;
    // WINLIVE: the HUD sheet follows the game picture (fast screen picture <-> full eye). Keep the chain of the other size
    // instead of destroying it, so a live switch back and forth reuses both (VR_ESSENTIALS: no swapchain churn mid-session).
    if (hud_.handle && (hud_.width != hw || hud_.height != hh)) {
      if (hudAlt_.handle && hudAlt_.width == hw && hudAlt_.height == hh) {
        std::swap(hud_, hudAlt_);
        BVR_LOG("[window] HUD layer: switched to the kept %ux%u chain (other: %ux%u)", hw, hh, hudAlt_.width, hudAlt_.height);
      } else if (!hudAlt_.handle) {
        hudAlt_ = std::move(hud_);
        hud_ = {};
        BVR_LOG("[window] HUD layer: new %ux%u chain, %ux%u kept", hw, hh, hudAlt_.width, hudAlt_.height);
      }
    }
    if (ensure_chain(hud_, hw, hh, "CreateHudChain")) {
      uint32_t idx = 0;
      XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
      if (XR_SUCCEEDED(xrAcquireSwapchainImage(hud_.handle, &ai, &idx))) {
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = XR_INFINITE_DURATION;
        bool w = XR_SUCCEEDED(xrWaitSwapchainImage(hud_.handle, &wi));
        uint64_t f =
            w ? copy_.blit_private(hudTex, hud_.images[idx].texture,
                                   D3D12_RESOURCE_STATE_COMMON,
                                   splitCorners ? Transfer::HudMaskBoxes
                                                : Transfer::Hud)
              : 0;
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        xrReleaseSwapchainImage(hud_.handle, &ri);
        if (f)
          hud_valid_ = true;
      }
    }
    if (splitCorners && ensure_chain(hudLow_, hw, hh, "CreateHudLowChain")) {
      uint32_t idx = 0;
      XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
      if (XR_SUCCEEDED(xrAcquireSwapchainImage(hudLow_.handle, &ai, &idx))) {
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = XR_INFINITE_DURATION;
        bool w = XR_SUCCEEDED(xrWaitSwapchainImage(hudLow_.handle, &wi));
        uint64_t f =
            w ? copy_.blit_private(hudTex, hudLow_.images[idx].texture,
                                   D3D12_RESOURCE_STATE_COMMON, Transfer::Hud)
              : 0;
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        xrReleaseSwapchainImage(hudLow_.handle, &ri);
        if (f)
          hud_low_valid_ = true;
      }
    }
  }
  if (hudTex && hud_valid_ && hud_.handle && config().hud_separate_layer) {
    const bool hudHeadMovedY = std::fabs(mid.y - hud_anchor_head_.y) > 0.20f;
    if (winHud) {
      // WINDOWHUD (AC4VR): the HUD sheet covers the screen rectangle, 2 cm in front of it.
      const Vec3 f = window_.fwd();
      hud_pose_ = window_.screen_pose();
      hud_pose_.position = {hud_pose_.position.x - f.x * 0.02f, hud_pose_.position.y,
                            hud_pose_.position.z - f.z * 0.02f};
      hud_placed_ = false;   // full-surround HUD re-anchors when the mode is switched off
    } else if (!hud_placed_ || !config().hud_room_fixed || hudHeadMovedY ||
               (config().hud_follow_deg > 0.0f && hud_turned_away(lPose.orientation, hud_pose_.orientation, config().hud_follow_deg))) {
      Mat4 m = mat4_from_quat_pos(lPose.orientation, {0, 0, 0});
      Vec4 fwd = mat4_mul_v4(m, {0, 0, -1, 0});
      float yaw = std::atan2(-fwd.x, -fwd.z);
      float dist = config().hud_distance_m;
      hud_pose_.orientation = {0, std::sin(yaw * 0.5f), 0,
                               std::cos(yaw * 0.5f)};
      hud_pose_.position = {mid.x - std::sin(yaw) * dist,
                            mid.y + config().hud_height_m,
                            mid.z - std::cos(yaw) * dist};
      hud_anchor_head_ = mid;
      hud_placed_ = true;
    }
    // Anvil draws 2D HUD icons at 1:1 pixel aspect inside the HUD sheet
    // (minimap is ~1:1 in texels), so match the HUD quad aspect to hud_.height
    // / hud_.width (undistorted circles & text)!
    const float hudTexAspect = static_cast<float>(hud_.height) /
                               static_cast<float>((std::max)(1u, hud_.width));
    const float fullW = winHud ? window_.width : config().hud_width_m;
    // WINDOWHUD: the sheet has the eye picture's pixel grid, which the screen shows at 16:9 - same mapping.
    const float fullH = winHud ? window_.height() : fullW * hudTexAspect;
    const Mat4 hm = mat4_from_quat_pos(hud_pose_.orientation, {0, 0, 0});
    const Vec4 hRight = mat4_mul_v4(hm, {1, 0, 0, 0});
    const Vec4 hUp = mat4_mul_v4(hm, {0, 1, 0, 0});

    // WINDOWHUDSINGLE (AC4VR 2026-11-29, JJ: single quad "sits on the screen"): in screen mode ONE quad for both eyes on the
    // screen (pose = screen pose + 2 cm, size = screen size, no per-eye shift) - current Virtual Desktop places quads per eye
    // itself, so the old per-eye pair doubled the depth (HUD floating in front). `window hud pair` = the old pair.
    const bool hudSingle = winHud && config().window_hud_single;
    {
      const int mode = winHud ? (hudSingle ? 2 : 1) : 0;
      if (mode != window_hud_mode_) {
        window_hud_mode_ = mode;
        BVR_LOG("[window] HUD layer: %s (sheet %ux%u)", mode == 2 ? "WINDOWHUDSINGLE - one quad for both eyes on the screen"
                                       : mode == 1 ? "per-eye pair on the screen (old)" : "full surround (per-eye pair)",
            hud_.width, hud_.height);
      }
    }
    // 1) Main HUD quad (per eye; bottom corners blanked when HUDBOXES split is
    // active)
    for (int i = 0; i < (hudSingle ? 1 : 2); ++i) {
      auto &q = hudQuads[i];
      const auto &ep = sample_.views[i].pose.position;
      q.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
      q.space = space_;
      q.eyeVisibility = hudSingle ? XR_EYE_VISIBILITY_BOTH : (i ? XR_EYE_VISIBILITY_RIGHT : XR_EYE_VISIBILITY_LEFT);
      q.subImage.swapchain = hud_.handle;
      q.subImage.imageRect = {{0, 0},
                              {static_cast<int32_t>(hud_.width),
                               static_cast<int32_t>(hud_.height)}};
      q.pose = hud_pose_;
      if (!hudSingle)
        q.pose.position = {hud_pose_.position.x - (ep.x - mid.x),
                           hud_pose_.position.y - (ep.y - mid.y),
                           hud_pose_.position.z - (ep.z - mid.z)};
      q.size = {fullW, fullH};
      layers[layerCount++] =
          reinterpret_cast<const XrCompositionLayerBaseHeader *>(&q);
    }

    // 2) HUDBOXES (exact ac4vr pattern): separate bottom-left (minimap/health:
    // x < 0.34, y > 0.62)
    //    and bottom-right (weapons/items: x > 0.72, y > 0.68) corner quads
    //    shifted vertically by splitM!
    if (splitCorners && hud_low_valid_ && hudLow_.handle) {
      const int32_t W = static_cast<int32_t>(hudLow_.width);
      const int32_t H = static_cast<int32_t>(hudLow_.height);
      const float mx = fullW / static_cast<float>((std::max)(1, W));
      const float my = fullH / static_cast<float>((std::max)(1, H));
      const float cx = 0.5f * static_cast<float>(W);
      const float cy = 0.5f * static_cast<float>(H);
      auto emit_box = [&](int slotBase, float fx0, float fx1, float fy0) {
        const int32_t x0 = static_cast<int32_t>(fx0 * W);
        const int32_t x1 = static_cast<int32_t>(fx1 * W);
        const int32_t y0 = static_cast<int32_t>(fy0 * H);
        const int32_t y1 = H;
        if (x1 - x0 < 2 || y1 - y0 < 2)
          return;
        const float dx = (0.5f * static_cast<float>(x0 + x1) - cx) * mx;
        const float dy =
            -(0.5f * static_cast<float>(y0 + y1) - cy) * my + splitM;
        for (int i = 0; i < 2; ++i) {
          auto &o = hudQuads[slotBase + i];
          const auto &ep = sample_.views[i].pose.position;
          o.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
          o.space = space_;
          o.eyeVisibility =
              i ? XR_EYE_VISIBILITY_RIGHT : XR_EYE_VISIBILITY_LEFT;
          o.subImage.swapchain = hudLow_.handle;
          o.subImage.imageRect = {{x0, y0}, {x1 - x0, y1 - y0}};
          o.size = {static_cast<float>(x1 - x0) * mx,
                    static_cast<float>(y1 - y0) * my};
          o.pose = hud_pose_;
          o.pose.position = {hud_pose_.position.x + hRight.x * dx + hUp.x * dy -
                                 (ep.x - mid.x),
                             hud_pose_.position.y + hRight.y * dx + hUp.y * dy -
                                 (ep.y - mid.y),
                             hud_pose_.position.z + hRight.z * dx + hUp.z * dy -
                                 (ep.z - mid.z)};
          layers[layerCount++] =
              reinterpret_cast<const XrCompositionLayerBaseHeader *>(&o);
        }
      };
      emit_box(2, 0.00f, 0.34f, 0.62f);
      emit_box(4, 0.72f, 1.00f, 0.68f);
    }
  }

  // In-headset VR Panel ("Jackdaw 1715 — Resynced") room-fixed quad
  XrCompositionLayerQuad panelQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
  if (panelTex && copy_.slot_free()) {
    const auto d = panelTex->GetDesc();
    if (ensure_chain(panel_, static_cast<uint32_t>(d.Width), d.Height,
                     "CreatePanelChain")) {
      uint32_t idx = 0;
      XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
      if (XR_SUCCEEDED(xrAcquireSwapchainImage(panel_.handle, &ai, &idx))) {
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = XR_INFINITE_DURATION;
        bool w = XR_SUCCEEDED(xrWaitSwapchainImage(panel_.handle, &wi));
        uint64_t f =
            w ? copy_.blit_private(panelTex, panel_.images[idx].texture,
                                   D3D12_RESOURCE_STATE_COMMON, config().panel_alpha ? Transfer::Hud : Transfer::Srgb)
              : 0;
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        xrReleaseSwapchainImage(panel_.handle, &ri);
        if (f)
          panel_valid_ = true;
      }
    }
  }
  if (panelTex && panel_valid_ && panel_.handle) {
    const float panelDist = config().panel_distance_m > 0.2f ? config().panel_distance_m : 1.6f;
    const float panelWide = config().panel_width_m > 0.1f ? config().panel_width_m : 1.55f;
    if (!panel_placed_ || std::fabs(mid.y - panel_anchor_head_.y) > 0.20f || panelDist != panel_placed_dist_) {
      Mat4 m = mat4_from_quat_pos(lPose.orientation, {0, 0, 0});
      Vec4 fwd = mat4_mul_v4(m, {0, 0, -1, 0});
      float yaw = std::atan2(-fwd.x, -fwd.z);
      const float dist = panelDist;
      panel_placed_dist_ = panelDist;
      panel_pose_.orientation = {0, std::sin(yaw * 0.5f), 0,
                                 std::cos(yaw * 0.5f)};
      panel_pose_.position = {mid.x - std::sin(yaw) * dist, mid.y - 0.05f,
                              mid.z - std::cos(yaw) * dist};
      panel_anchor_head_ = mid;
      panel_placed_ = true;
    }
    const float aspect = static_cast<float>(panel_.height) /
                         static_cast<float>((std::max)(1u, panel_.width));
    panelQuad.layerFlags = config().panel_alpha ? XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT : 0;
    if (config().panel_alpha) panelQuad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    panelQuad.space = space_;
    panelQuad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    panelQuad.subImage.swapchain = panel_.handle;
    panelQuad.subImage.imageRect = {{0, 0},
                                    {static_cast<int32_t>(panel_.width),
                                     static_cast<int32_t>(panel_.height)}};
    panelQuad.pose = panel_pose_;
    panelQuad.size = {panelWide, panelWide * aspect};
    layers[layerCount++] =
        reinterpret_cast<const XrCompositionLayerBaseHeader *>(&panelQuad);
  } else if (!panelTex) {
    panel_placed_ = false;
  }

  // Next time a flat menu/pause screen opens, anchor it cleanly at the player's
  // current eye height & heading!
  preview_placed_ = false;

  // Bank the exact submitted stereo layers for Batman City / ac4vr REPEAT (fps_lock_45)
  repeat_.proj = projLayer;
  repeat_.pv = pv;
  repeat_.proj.views = repeat_.pv.data();
  repeat_.hudQuadCount = 0;
  if (hudTex && hud_valid_ && hud_.handle && config().hud_separate_layer) {
    repeat_.hudQuadCount = (splitCorners && hud_low_valid_ && hudLow_.handle) ? 6u
                           : (window_.valid && config().window_hud_single) ? 1u : 2u;
    repeat_.hudQuads = hudQuads;
  }
  repeat_.hasPanel = (panelTex && panel_valid_ && panel_.handle);
  if (repeat_.hasPanel) {
    repeat_.panelQuad = panelQuad;
  }
  repeat_.last_new_display_time = sample_.display_time;
  repeat_.valid = true;

  XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
  ei.displayTime = sample_.display_time;
  ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  ei.layerCount = layerCount;
  ei.layers = layers;
  begun_ = false;
  return xr_ok(xrEndFrame(session_, &ei), "EndStereoFrame");
}

bool OpenXRD3D12::submit_flat(ID3D12Resource *flatTex, Transfer transfer,
                              ID3D12Resource *panelTex) {
  if (!begun_)
    return false;
  repeat_.valid = false;
  if (!sample_.should_render)
    return cancel_frame();

  ensure_black_backdrop();

  const auto &lPose = sample_.views[0].pose;
  const auto &rPose = sample_.views[1].pose;
  const XrVector3f mid{(lPose.position.x + rPose.position.x) * 0.5f,
                       (lPose.position.y + rPose.position.y) * 0.5f,
                       (lPose.position.z + rPose.position.z) * 0.5f};

  if (flatTex && copy_.slot_free()) {
    uint32_t idx = 0;
    XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (XR_SUCCEEDED(xrAcquireSwapchainImage(eyes_[0].handle, &ai, &idx))) {
      XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
      wi.timeout = XR_INFINITE_DURATION;
      bool w = XR_SUCCEEDED(xrWaitSwapchainImage(eyes_[0].handle, &wi));
      uint64_t f = w ? copy_.blit_private(flatTex, eyes_[0].images[idx].texture,
                                          D3D12_RESOURCE_STATE_COMMON, transfer)
                     : 0;
      XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
      xrReleaseSwapchainImage(eyes_[0].handle, &ri);
      if (f) {
        const auto d = flatTex->GetDesc();
        preview_aspect_ = static_cast<float>(d.Width) /
                          static_cast<float>((std::max)(1u, d.Height));
        const float dy = std::fabs(mid.y - preview_anchor_head_.y);
        const float dh = std::hypot(mid.x - preview_anchor_head_.x,
                                    mid.z - preview_anchor_head_.z);
        if (!preview_placed_ || dy > 0.12f || dh > 0.40f) {
          Mat4 m = mat4_from_quat_pos(lPose.orientation, {0, 0, 0});
          Vec4 fwd = mat4_mul_v4(m, {0, 0, -1, 0});
          float yaw = std::atan2(-fwd.x, -fwd.z);
          preview_pose_.orientation = {0, std::sin(yaw * 0.5f), 0,
                                       std::cos(yaw * 0.5f)};
          preview_pose_.position = {mid.x - std::sin(yaw) * 2.8f, mid.y,
                                    mid.z - std::cos(yaw) * 2.8f};
          preview_anchor_head_ = mid;
          preview_placed_ = true;
        }
        preview_valid_ = true;
        eyes_valid_[0] = eyes_valid_[1] = false; // swapped eye0 for preview
        hud_placed_ =
            false; // Re-anchor HUD cleanly when returning to 3D gameplay
      }
    }
  }

  const XrCompositionLayerBaseHeader *layers[4]{};
  uint32_t layerCount = 0;

  // Full-FOV black projection backdrop under flat quads (SCREENPAD — Virtual
  // Desktop requirement!)
  XrCompositionLayerProjection bg{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
  std::array<XrCompositionLayerProjectionView, 2> bgv{
      {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
       {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}}};
  if (black_ready_) {
    for (int i = 0; i < 2; ++i) {
      bgv[i].pose = sample_.views[i].pose;
      bgv[i].fov = sample_.views[i].fov;
      bgv[i].subImage.swapchain = black_.handle;
      bgv[i].subImage.imageRect = {{0, 0},
                                   {static_cast<int32_t>(black_.width),
                                    static_cast<int32_t>(black_.height)}};
    }
    bg.space = space_;
    bg.viewCount = 2;
    bg.views = bgv.data();
    layers[layerCount++] =
        reinterpret_cast<const XrCompositionLayerBaseHeader *>(&bg);
  }

  XrCompositionLayerQuad screenQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
  if (preview_valid_) {
    float w = 2.8f * (config().menu_width_pct / 55.0f);
    screenQuad.space = space_;
    screenQuad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    screenQuad.pose = preview_pose_;
    screenQuad.size = {w, w / (std::max)(0.5f, preview_aspect_)};
    screenQuad.subImage.swapchain = eyes_[0].handle;
    screenQuad.subImage.imageRect = {{0, 0},
                                     {static_cast<int32_t>(eyes_[0].width),
                                      static_cast<int32_t>(eyes_[0].height)}};
    layers[layerCount++] =
        reinterpret_cast<const XrCompositionLayerBaseHeader *>(&screenQuad);
  }

  XrCompositionLayerQuad panelQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
  if (panelTex && copy_.slot_free()) {
    const auto d = panelTex->GetDesc();
    if (ensure_chain(panel_, static_cast<uint32_t>(d.Width), d.Height,
                     "CreatePanelChainFlat")) {
      uint32_t idx = 0;
      XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
      if (XR_SUCCEEDED(xrAcquireSwapchainImage(panel_.handle, &ai, &idx))) {
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = XR_INFINITE_DURATION;
        bool w = XR_SUCCEEDED(xrWaitSwapchainImage(panel_.handle, &wi));
        uint64_t f =
            w ? copy_.blit_private(panelTex, panel_.images[idx].texture,
                                   D3D12_RESOURCE_STATE_COMMON, config().panel_alpha ? Transfer::Hud : Transfer::Srgb)
              : 0;
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        xrReleaseSwapchainImage(panel_.handle, &ri);
        if (f)
          panel_valid_ = true;
      }
    }
  }
  if (panelTex && panel_valid_ && panel_.handle) {
    const float panelDist = config().panel_distance_m > 0.2f ? config().panel_distance_m : 1.55f;
    const float panelWide = config().panel_width_m > 0.1f ? config().panel_width_m : 1.50f;
    if (!panel_placed_ || std::fabs(mid.y - panel_anchor_head_.y) > 0.20f || panelDist != panel_placed_dist_) {
      Mat4 m = mat4_from_quat_pos(lPose.orientation, {0, 0, 0});
      Vec4 fwd = mat4_mul_v4(m, {0, 0, -1, 0});
      float yaw = std::atan2(-fwd.x, -fwd.z);
      const float dist = panelDist;
      panel_placed_dist_ = panelDist;
      panel_pose_.orientation = {0, std::sin(yaw * 0.5f), 0,
                                 std::cos(yaw * 0.5f)};
      panel_pose_.position = {mid.x - std::sin(yaw) * dist, mid.y - 0.05f,
                              mid.z - std::cos(yaw) * dist};
      panel_anchor_head_ = mid;
      panel_placed_ = true;
    }
    const float aspect = static_cast<float>(panel_.height) /
                         static_cast<float>((std::max)(1u, panel_.width));
    if (config().panel_alpha) panelQuad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    panelQuad.space = space_;
    panelQuad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    panelQuad.subImage.swapchain = panel_.handle;
    panelQuad.subImage.imageRect = {{0, 0},
                                    {static_cast<int32_t>(panel_.width),
                                     static_cast<int32_t>(panel_.height)}};
    panelQuad.pose = panel_pose_;
    panelQuad.size = {panelWide, panelWide * aspect};
    layers[layerCount++] =
        reinterpret_cast<const XrCompositionLayerBaseHeader *>(&panelQuad);
  } else if (!panelTex) {
    panel_placed_ = false;
  }

  XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
  ei.displayTime = sample_.display_time;
  ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  ei.layerCount = layerCount;
  ei.layers = layerCount ? layers : nullptr;
  begun_ = false;
  return xr_ok(xrEndFrame(session_, &ei), "EndFlatFrame");
}

bool OpenXRD3D12::cancel_frame() {
  if (!begun_)
    return true;
  XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
  ei.displayTime = sample_.display_time;
  ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  ei.layerCount = 0;
  ei.layers = nullptr;
  begun_ = false;
  return xr_ok(xrEndFrame(session_, &ei), "CancelFrame");
}

} // namespace bvr::d3d12

namespace bvr::d3d12 {
XrConfig& config() { static XrConfig c; return c; }
XrStats& stats() { static XrStats s; return s; }
} // namespace bvr::d3d12
