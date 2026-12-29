#pragma once
// vrcore projection policy (2026-12-09). Which window each engine caller gets, as tangents (engine-specific matrix
// writing stays in the game; see d3d12/vr_math12.hpp patch_anvil_* for one engine's version).
//
// RULE (references/Framework/Stereo Reconstruction/Invisible_Infill.pdf 9.11-9.12, RefMod 0.7.68-69; memory
// projection-per-caller-exact-vs-covering; VR_ESSENTIALS §3):
//   Picture      - the eye's EXACT window (runtime tangents, off-centre).
//   ViewRecord   - EXACT: the frame's stored projection / view-projection / previous-frame copies that temporal effects
//                  (AO, reflections, fog/haze history, motion vectors) reproject with. Covering here = every temporal
//                  effect fetches history 2x the off-centre shift away.
//   Occlusion    - EXACT (occlusion queries / HZB built for the picture).
//   Culling      - COVERING: centred, symmetric, wide enough for the exact window (+ margin), turned with the head.
// List every caller BY NAME in the mod's notes. A centred lens hides every error of this kind: test with the shifted
// lens (off-centre) after any change to views, projections or their hooks.
#include <algorithm>
#include <cmath>

namespace bvr::projection {

enum class Caller { Picture, ViewRecord, Occlusion, Culling };

// Tangents of a window: left/down negative, right/up positive (OpenXR angle convention, tan of each).
struct Tangents {
    float left{}, right{}, up{}, down{};
    float width() const { return right - left; }
    float height() const { return up - down; }
    bool centred(float eps = 1e-4f) const { return std::fabs(left + right) < eps && std::fabs(up + down) < eps; }
};

inline Tangents from_angles(float angleLeft, float angleRight, float angleUp, float angleDown) {
    return {std::tan(angleLeft), std::tan(angleRight), std::tan(angleUp), std::tan(angleDown)};
}

// Covering symmetric window of one eye: X = max(-l, r), Y = max(u, -d), times margin (1.0 = exact cover).
inline Tangents covering(const Tangents& t, float margin = 1.0f) {
    const float x = std::max(-t.left, t.right) * margin, y = std::max(t.up, -t.down) * margin;
    return {-x, x, y, -y};
}

// Covering window of BOTH eyes (one culling pass for a pair, or a rebuilt-eye drawn view).
inline Tangents covering_pair(const Tangents& a, const Tangents& b, float margin = 1.0f) {
    const Tangents u{std::min(a.left, b.left), std::max(a.right, b.right), std::max(a.up, b.up), std::min(a.down, b.down)};
    return covering(u, margin);
}

// The policy: what a given caller must receive for this eye.
inline Tangents for_caller(Caller c, const Tangents& eyeExact, float cullMargin = 1.06f) {
    return c == Caller::Culling ? covering(eyeExact, cullMargin) : eyeExact;
}

inline const char* name(Caller c) {
    switch (c) {
    case Caller::Picture: return "picture";
    case Caller::ViewRecord: return "view record";
    case Caller::Occlusion: return "occlusion";
    case Caller::Culling: return "culling";
    }
    return "?";
}

// Symmetric-projection terms of a covering window (D3D style P[0] = 1/X, P[5] = 1/Y, P[8] = P[9] = 0).
inline void symmetric_scale(const Tangents& covering, float& p0, float& p5) {
    p0 = 1.0f / std::max(1e-4f, covering.right);
    p5 = 1.0f / std::max(1e-4f, covering.up);
}

// Off-centre terms of an exact window for a D3D-style LEFT-handed projection (row vectors, clip w = +z):
//   x_ndc = P[0] * x/z + P[8]  ->  P[0] = 2/(r-l), P[8] = -(r+l)/(r-l);  P[5] = 2/(u-d), P[9] = -(u+d)/(u-d).
// Right-handed engines (w = -z) use the opposite sign for P[8] / P[9]. Check against the game's own matrix once
// (VR_ESSENTIALS §3; memory dlss-jitter-sign-clip-w).
inline void off_centre_terms(const Tangents& t, float& p0, float& p5, float& p8, float& p9) {
    p0 = 2.0f / std::max(1e-4f, t.width());
    p5 = 2.0f / std::max(1e-4f, t.height());
    p8 = -(t.right + t.left) / std::max(1e-4f, t.width());
    p9 = -(t.up + t.down) / std::max(1e-4f, t.height());
}

} // namespace bvr::projection
