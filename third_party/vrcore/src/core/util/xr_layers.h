#pragma once
// LAYERSOFF (VR_ESSENTIALS §10; ACBF common.cpp 2026-12): keep foreign OpenXR API layers (ReShade, OpenXR Toolkit,
// OFXR Bridge unless allowed, any other implicit layer with a disable_environment) out of this process, so they never
// intercept our hooks or break submission. Virtual Desktop's own layers are left alone. Call before xrCreateInstance.
namespace bvr::xrlayers {
void disable_foreign(bool allowOfxrBridge);
} // namespace bvr::xrlayers
