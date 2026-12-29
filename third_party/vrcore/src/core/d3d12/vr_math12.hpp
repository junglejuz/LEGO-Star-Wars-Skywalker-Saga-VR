#pragma once
#include <openxr/openxr.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace bvr::d3d12 {

struct Vec3 { float x{}, y{}, z{}; };
struct Vec4 { float x{}, y{}, z{}, w{}; };
struct Quat { float x{}, y{}, z{}, w{1.0f}; };

// Column-major 4x4 matrix: m[col * 4 + row] (matches Anvil & GLM & HLSL column_major).
struct Mat4 {
    float m[16]{
        1,0,0,0,
        0,1,0,0,
        0,0,1,0,
        0,0,0,1
    };
    float& at(int col, int row) { return m[col * 4 + row]; }
    float at(int col, int row) const { return m[col * 4 + row]; }
};

struct EyeView {
    XrPosef pose{{0, 0, 0, 1}, {0, 0, 0}};
    XrFovf fov{-0.85f, 0.85f, 0.85f, -0.85f};
};

inline Vec3 v3_add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 v3_sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 v3_scale(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float v3_dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 v3_cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float v3_len(Vec3 a) { return std::sqrt(v3_dot(a, a)); }
inline Vec3 v3_norm(Vec3 a) {
    float l = v3_len(a);
    return l > 1e-6f ? v3_scale(a, 1.0f / l) : Vec3{0, 0, 1};
}

inline Mat4 mat4_identity() { return Mat4{}; }

inline Mat4 mat4_mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int c = 0; c < 4; ++c) {
        for (int row = 0; row < 4; ++row) {
            r.at(c, row) =
                a.at(0, row) * b.at(c, 0) +
                a.at(1, row) * b.at(c, 1) +
                a.at(2, row) * b.at(c, 2) +
                a.at(3, row) * b.at(c, 3);
        }
    }
    return r;
}

inline Vec4 mat4_mul_v4(const Mat4& a, Vec4 v) {
    return {
        a.at(0, 0) * v.x + a.at(1, 0) * v.y + a.at(2, 0) * v.z + a.at(3, 0) * v.w,
        a.at(0, 1) * v.x + a.at(1, 1) * v.y + a.at(2, 1) * v.z + a.at(3, 1) * v.w,
        a.at(0, 2) * v.x + a.at(1, 2) * v.y + a.at(2, 2) * v.z + a.at(3, 2) * v.w,
        a.at(0, 3) * v.x + a.at(1, 3) * v.y + a.at(2, 3) * v.z + a.at(3, 3) * v.w
    };
}

inline XrQuaternionf quat_mul(XrQuaternionf a, XrQuaternionf b) {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
    };
}

inline XrQuaternionf quat_from_yaw_pitch(float yaw, float pitch) {
    const float cy = std::cos(yaw * 0.5f), sy = std::sin(yaw * 0.5f);
    const float cp = std::cos(pitch * 0.5f), sp = std::sin(pitch * 0.5f);
    // Matches mat4_mul(mat4_rot_y(yaw), mat4_rot_x(pitch))
    XrQuaternionf qy{0.0f, sy, 0.0f, cy};
    XrQuaternionf qp{sp, 0.0f, 0.0f, cp};
    return quat_mul(qy, qp);
}

inline Mat4 mat4_from_quat_pos(XrQuaternionf q, XrVector3f p) {
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    const float inv = len > 1e-6f ? 1.0f / len : 1.0f;
    const float x = q.x * inv, y = q.y * inv, z = q.z * inv, w = q.w * inv;
    const float xx = x * x, yy = y * y, zz = z * z;
    const float xy = x * y, xz = x * z, yz = y * z;
    const float wx = w * x, wy = w * y, wz = w * z;
    Mat4 r{};
    r.at(0, 0) = 1.0f - 2.0f * (yy + zz);
    r.at(0, 1) = 2.0f * (xy + wz);
    r.at(0, 2) = 2.0f * (xz - wy);
    r.at(0, 3) = 0.0f;

    r.at(1, 0) = 2.0f * (xy - wz);
    r.at(1, 1) = 1.0f - 2.0f * (xx + zz);
    r.at(1, 2) = 2.0f * (yz + wx);
    r.at(1, 3) = 0.0f;

    r.at(2, 0) = 2.0f * (xz + wy);
    r.at(2, 1) = 2.0f * (yz - wx);
    r.at(2, 2) = 1.0f - 2.0f * (xx + yy);
    r.at(2, 3) = 0.0f;

    r.at(3, 0) = p.x;
    r.at(3, 1) = p.y;
    r.at(3, 2) = p.z;
    r.at(3, 3) = 1.0f;
    return r;
}

inline Mat4 mat4_rot_y(float rad) {
    Mat4 r{};
    float c = std::cos(rad), s = std::sin(rad);
    r.at(0, 0) = c;  r.at(2, 0) = s;
    r.at(0, 2) = -s; r.at(2, 2) = c;
    return r;
}

inline Mat4 mat4_rot_x(float rad) {
    Mat4 r{};
    float c = std::cos(rad), s = std::sin(rad);
    r.at(1, 1) = c; r.at(2, 1) = -s;
    r.at(1, 2) = s; r.at(2, 2) = c;
    return r;
}

inline Mat4 mat4_rot_z(float rad) {
    Mat4 r{};
    float c = std::cos(rad), s = std::sin(rad);
    r.at(0, 0) = c; r.at(1, 0) = -s;
    r.at(0, 1) = s; r.at(1, 1) = c;
    return r;
}

inline Mat4 mat4_translate(float x, float y, float z) {
    Mat4 r{};
    r.at(3, 0) = x; r.at(3, 1) = y; r.at(3, 2) = z;
    return r;
}

// Change of basis: OpenXR Y-up (-Z forward, +X right, +Y up) -> Anvil Z-up (+Y forward, +X right, +Z up).
// Verified [STATIC] in ACBlackFlag.exe 0x444c830 (ViewMatrixBuilder swaps rows 1 & 2, negates Y).
// B maps XR vec (x, y, z) -> Anvil vec (x, -z, y):
//   col 0 = (1,  0, 0, 0)  [XR +X -> Anvil +X right]
//   col 1 = (0,  0, 1, 0)  [XR +Y -> Anvil +Z up]
//   col 2 = (0, -1, 0, 0)  [XR +Z(back) -> Anvil -Y(back), so XR -Z(fwd) -> Anvil +Y(fwd)]
inline Mat4 anvil_basis_xr_to_zup() {
    Mat4 b{};
    b.at(0, 0) = 1; b.at(0, 1) = 0;  b.at(0, 2) = 0;
    b.at(1, 0) = 0; b.at(1, 1) = 0;  b.at(1, 2) = 1;
    b.at(2, 0) = 0; b.at(2, 1) = -1; b.at(2, 2) = 0;
    return b;
}

// Inverse of B (transpose, since B is orthogonal): maps Anvil (x, y, z) -> XR (x, z, -y)
inline Mat4 anvil_basis_zup_to_xr() {
    Mat4 bi{};
    bi.at(0, 0) = 1; bi.at(0, 1) = 0; bi.at(0, 2) = 0;
    bi.at(1, 0) = 0; bi.at(1, 1) = 0; bi.at(1, 2) = -1;
    bi.at(2, 0) = 0; bi.at(2, 1) = 1; bi.at(2, 2) = 0;
    return bi;
}

// Remove pitch & roll from an Anvil Z-up camera-to-world matrix (col0=right, col1=fwd(+Y), col2=up(+Z), col3=pos).
inline Mat4 remove_pitch_anvil_zup(const Mat4& cam) {
    Vec3 fwd{cam.at(1, 0), cam.at(1, 1), 0.0f};
    if (v3_len(fwd) < 1e-4f) return cam;
    fwd = v3_norm(fwd);
    const Vec3 up{0.0f, 0.0f, 1.0f};
    const Vec3 right = v3_norm(v3_cross(fwd, up));
    Mat4 r = cam;
    r.at(0, 0) = right.x; r.at(0, 1) = right.y; r.at(0, 2) = right.z; r.at(0, 3) = 0.0f;
    r.at(1, 0) = fwd.x;   r.at(1, 1) = fwd.y;   r.at(1, 2) = fwd.z;   r.at(1, 3) = 0.0f;
    r.at(2, 0) = up.x;    r.at(2, 1) = up.y;    r.at(2, 2) = up.z;    r.at(2, 3) = 0.0f;
    return r;
}

// Heading-only recenter state in OpenXR Y-up space.
struct RecenterState {
    bool valid{false};
    float ref_yaw{0.0f};
    XrVector3f ref_pos{0, 0, 0};

    void capture(const EyeView views[2]) {
        const auto& l = views[0].pose;
        const auto& r = views[1].pose;
        ref_pos = {
            (l.position.x + r.position.x) * 0.5f,
            (l.position.y + r.position.y) * 0.5f,
            (l.position.z + r.position.z) * 0.5f
        };
        Mat4 m = mat4_from_quat_pos(l.orientation, {0, 0, 0});
        Vec4 fwd = mat4_mul_v4(m, {0, 0, -1, 0});
        ref_yaw = std::atan2(-fwd.x, -fwd.z);
        valid = true;
    }

    // Returns recentered eye transform in OpenXR Y-up space (metres * worldScale).
    Mat4 recentered_eye_xr(const XrPosef& eyePose, float worldScale) const {
        XrVector3f rel{
            (eyePose.position.x - ref_pos.x) * worldScale,
            (eyePose.position.y - ref_pos.y) * worldScale,
            (eyePose.position.z - ref_pos.z) * worldScale
        };
        // Rotate by -ref_yaw around Y
        Mat4 invYaw = mat4_rot_y(-ref_yaw);
        Vec4 rp = mat4_mul_v4(invYaw, {rel.x, rel.y, rel.z, 1.0f});
        Mat4 eyeM = mat4_from_quat_pos(eyePose.orientation, {0, 0, 0});
        Mat4 res = mat4_mul(invYaw, eyeM);
        res.at(3, 0) = rp.x;
        res.at(3, 1) = rp.y;
        res.at(3, 2) = rp.z;
        res.at(3, 3) = 1.0f;
        return res;
    }
};

inline Vec3 quat_rotate_v3(XrQuaternionf q, Vec3 v) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = v3_scale(v3_cross(u, v), 2.0f);
    return v3_add(v3_add(v, v3_scale(t, q.w)), v3_cross(u, t));
}

// AC4VR WINDOW port: a 16:9 screen hanging in the room. The seat (anchor = head point, level heading yaw) is taken
// when the mode is switched on or on a recentre; size / distance changes rebuild from the same anchor (WINDOWKEEP).
// The game's eyes sit at anchor +- half_ipd looking straight along the heading, each through the screen's frame
// (off-axis lens, zero parallax at the screen = a 3D TV). The compositor draws each eye's picture on the screen
// rectangle as seen from the REAL located eye. Both sides use this one struct so they always agree.
struct WindowSeat {
    bool valid{false};
    XrVector3f anchor{0, 0, 0};
    float yaw{0.0f};
    float half_ipd{0.032f};
    float dist{3.0f};
    float width{4.3f};
    bool lean{true};        // WINDOWLEAN (AC4VR port 2026-12-05): the seat follows head MOVEMENT relative to the anchor, never head turns
    float view_tan{0.0f};   // WINDOWVIEW: tan(horizontal view / 2) the game renders; 0 = the screen's own angle (true window)

    float height() const { return width * 9.0f / 16.0f; }
    XrQuaternionf orient() const { return {0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)}; }
    Vec3 fwd() const { return {-std::sin(yaw), 0.0f, -std::cos(yaw)}; }
    Vec3 right() const { return {std::cos(yaw), 0.0f, -std::sin(yaw)}; }
    Vec3 centre() const {
        const Vec3 f = fwd();
        return {anchor.x + f.x * dist, anchor.y, anchor.z + f.z * dist};
    }
    XrPosef screen_pose() const {
        const Vec3 c = centre();
        return {orient(), {c.x, c.y, c.z}};
    }
    // Take a new anchor from the real located views (mid point, level heading of the left eye, measured IPD).
    void anchor_from(const EyeView v[2]) {
        const auto &l = v[0].pose.position, &r = v[1].pose.position;
        anchor = {(l.x + r.x) * 0.5f, (l.y + r.y) * 0.5f, (l.z + r.z) * 0.5f};
        const Vec3 f = quat_rotate_v3(v[0].pose.orientation, {0.0f, 0.0f, -1.0f});
        yaw = std::atan2(-f.x, -f.z);
        const float d = v3_len({r.x - l.x, r.y - l.y, r.z - l.z});
        half_ipd = (d > 0.04f && d < 0.09f) ? d * 0.5f : 0.032f;
        valid = true;
    }
    // The fixed seat the GAME renders from: level, straight ahead, off-axis lens through the screen frame.
    void eye_views(EyeView out[2]) const {
        // WINDOWVIEW (AC4VR get_stereo_pose): T = tan(half the horizontal view), vertical = 9/16 of it, zero parallax at the
        // screen distance C: angles = atan(-T - ex/C), atan(T - ex/C), +-atan(T * 9/16). With view_tan 0, T = the screen's own
        // half-width / distance (the true window, identical to the old formula).
        const Vec3 rt = right(), fw = fwd();
        const float C = (std::max)(0.3f, dist);
        const float T = view_tan > 0.05f ? view_tan : (width * 0.5f) / C, TV = T * 9.0f / 16.0f;
        // WINDOWLEAN: the real head centre (out[] holds the located views on entry) relative to the anchor, in the screen's level
        // frame (x right, y up, z back), scaled room -> shown scene (screen half width -> T*C); each eye's window = the screen
        // frame seen from there.
        float lx = 0.0f, ly = 0.0f, lz = 0.0f;
        if (lean) {
            const auto &l = out[0].pose.position, &r = out[1].pose.position;
            const float vx = (l.x + r.x) * 0.5f - anchor.x, vy = (l.y + r.y) * 0.5f - anchor.y, vz = (l.z + r.z) * 0.5f - anchor.z;
            const float k = width > 0.1f ? T * C / (width * 0.5f) : 1.0f;
            lx = (std::clamp)(vx * rt.x + vz * rt.z, -1.0f, 1.0f) * k;
            ly = (std::clamp)(vy, -1.0f, 1.0f) * k;
            lz = (std::clamp)(-(vx * fw.x + vz * fw.z), -0.6f * C, 2.0f) * k;
            if (!std::isfinite(lx + ly + lz)) lx = ly = lz = 0.0f;
        }
        const float D = C + lz;
        for (int i = 0; i < 2; ++i) {
            const float x = (i ? half_ipd : -half_ipd) + lx;
            out[i].pose.orientation = orient();
            out[i].pose.position = {anchor.x + rt.x * x - fw.x * lz, anchor.y + ly, anchor.z + rt.z * x - fw.z * lz};
            out[i].fov.angleLeft = std::atan((-T * C - x) / D);
            out[i].fov.angleRight = std::atan((T * C - x) / D);
            out[i].fov.angleUp = std::atan((TV * C - ly) / D);
            out[i].fov.angleDown = std::atan((-TV * C - ly) / D);
        }
    }
    // Screen corners in room space: top-left, top-right, bottom-left, bottom-right (triangle-strip order).
    void corners(Vec3 out[4]) const {
        const Vec3 c = centre(), rt = right();
        const float hw = width * 0.5f, hh = height() * 0.5f;
        for (int k = 0; k < 4; ++k) {
            const float sx = (k & 1) ? hw : -hw, sy = (k & 2) ? -hh : hh;
            out[k] = {c.x + rt.x * sx, c.y + sy, c.z + rt.z * sx};
        }
    }
    // Clip-space positions (x, y, z, w) of the four corners through a located eye (pose + fov tangents). Clipping
    // against z >= 0 (near plane 1 cm) and the side planes is left to the rasterizer, so a screen partly behind the
    // eye or outside its view is cut correctly; uv stays perspective-correct.
    static void clip_corners(const EyeView &ev, const Vec3 c[4], float out[16]) {
        const XrQuaternionf qi{-ev.pose.orientation.x, -ev.pose.orientation.y, -ev.pose.orientation.z, ev.pose.orientation.w};
        const float tl = std::tan(ev.fov.angleLeft), tr = std::tan(ev.fov.angleRight);
        const float tu = std::tan(ev.fov.angleUp), td = std::tan(ev.fov.angleDown);
        for (int k = 0; k < 4; ++k) {
            const Vec3 p = quat_rotate_v3(qi, {c[k].x - ev.pose.position.x, c[k].y - ev.pose.position.y, c[k].z - ev.pose.position.z});
            const float w = -p.z;
            out[k * 4 + 0] = (2.0f * p.x - (tr + tl) * w) / (tr - tl);
            out[k * 4 + 1] = (2.0f * p.y - (tu + td) * w) / (tu - td);
            out[k * 4 + 2] = w - 0.01f;
            out[k * 4 + 3] = w;
        }
    }
};

// Shifted / Angled / Centred lens projection patcher for Anvil 0x4b67d30 (column-major RH, w=-z).
// Preserves the engine's own depth row (m[10], m[11], m[14], m[15]) untouched per playbook A3 §A3.1!
struct LensParams {
    float tan_l{}, tan_r{}, tan_u{}, tan_d{};
    float sx{}, sy{}, ox{}, oy{};
    // For angled eyes: yaw/pitch rotation applied to the eye camera, and the declared FOV.
    float turn_yaw{}, turn_pitch{};
    XrFovf declared_fov{};
};

inline LensParams compute_lens(const XrFovf& fov, int lensMode, float turnMarginPct) {
    LensParams lp{};
    const float l = std::tan(fov.angleLeft);   // negative
    const float r = std::tan(fov.angleRight);  // positive
    const float u = std::tan(fov.angleUp);     // positive
    const float d = std::tan(fov.angleDown);   // negative

    if (lensMode == 2) {
        // SHIFTED LENS (OFFAXIS): exact asymmetric off-center frustum, zero wasted pixels!
        // OVERSCAN (T2, 2026-11-26): widen every edge by turnMarginPct so fast head turns
        // reproject into rendered picture instead of black. The widened window is DECLARED
        // too (declared FOV == rendered FOV, FAIL-STR-009); the runtime crops the excess.
        const float m = 1.0f + turnMarginPct * 0.01f;
        const float lm = l * m, rm = r * m, um = u * m, dm = d * m;
        lp.tan_l = lm; lp.tan_r = rm; lp.tan_u = um; lp.tan_d = dm;
        const float w = rm - lm, h = um - dm;
        lp.sx = 2.0f / w;
        lp.sy = 2.0f / h;
        lp.ox = (rm + lm) / w;
        lp.oy = (um + dm) / h;
        lp.declared_fov = {std::atan(lm), std::atan(rm), std::atan(um), std::atan(dm)};
    } else if (lensMode == 1) {
        // ANGLED EYES (TURNEDEYE, ported from ac4vr turn_for): turn eye to frustum midpoint and
        // enclose all 4 rotated corner rays with a 100% centred lens (ox=0, oy=0) so Anvil's
        // deferred shadows, AO, water reflections, and DLSS stay natively aligned!
        const float midH = 0.5f * (fov.angleLeft + fov.angleRight);
        const float midV = 0.5f * (fov.angleUp + fov.angleDown);
        lp.turn_yaw = -midH;   // XR +yaw turns left; midH > 0 means frustum shifted right -> yaw negative
        lp.turn_pitch = midV;
        const XrQuaternionf qt = quat_from_yaw_pitch(lp.turn_yaw, lp.turn_pitch);
        const XrQuaternionf qi{-qt.x, -qt.y, -qt.z, qt.w};
        const Mat4 invTurn = mat4_from_quat_pos(qi, {0.0f, 0.0f, 0.0f});
        float tx = 0.0f, ty = 0.0f;
        const float xs[2] = {l, r};
        const float ys[2] = {d, u};
        for (float cx : xs) {
            for (float cy : ys) {
                const Vec4 rv = mat4_mul_v4(invTurn, {cx, cy, -1.0f, 0.0f});
                if (rv.z < -1e-4f) {
                    tx = (std::max)(tx, std::fabs(rv.x / -rv.z));
                    ty = (std::max)(ty, std::fabs(rv.y / -rv.z));
                }
            }
        }
        const float margin = 1.0f + turnMarginPct * 0.01f;
        tx *= margin;
        ty *= margin;
        lp.tan_l = -tx; lp.tan_r = tx; lp.tan_u = ty; lp.tan_d = -ty;
        lp.sx = 1.0f / tx;
        lp.sy = 1.0f / ty;
        lp.ox = 0.0f;
        lp.oy = 0.0f;
        const float halfH = std::atan(tx);
        const float halfV = std::atan(ty);
        lp.declared_fov = {-halfH, halfH, halfV, -halfV};
    } else {
        // CENTRED LENS: straight eye + symmetric covering frustum.
        const float maxX = (std::max)(-l, r);
        const float maxY = (std::max)(u, -d);
        lp.tan_l = -maxX; lp.tan_r = maxX; lp.tan_u = maxY; lp.tan_d = -maxY;
        lp.sx = 1.0f / maxX;
        lp.sy = 1.0f / maxY;
        lp.ox = 0.0f;
        lp.oy = 0.0f;
        const float ax = std::atan(maxX), ay = std::atan(maxY);
        lp.declared_fov = {-ax, ax, ay, -ay};
    }
    return lp;
}

// One Centred symmetric lens covering BOTH eyes from the runtime's own angles (Stereo_Recon_v2 Part 2.3):
// identical framing in both eyes -> edge fill ~0%, zero screen-anchored shimmer, works on any headset shape.
inline LensParams compute_covering_centred_lens(const XrFovf& fov0, const XrFovf& fov1, float turnMarginPct = 0.0f) {
    const float m = 1.0f + (std::max)(0.0f, turnMarginPct) * 0.01f;
    const float maxX = (std::max)({-std::tan(fov0.angleLeft), std::tan(fov0.angleRight),
                                   -std::tan(fov1.angleLeft), std::tan(fov1.angleRight)}) * m;
    const float maxY = (std::max)({std::tan(fov0.angleUp), -std::tan(fov0.angleDown),
                                   std::tan(fov1.angleUp), -std::tan(fov1.angleDown)}) * m;
    LensParams lp{};
    lp.tan_l = -maxX; lp.tan_r = maxX; lp.tan_u = maxY; lp.tan_d = -maxY;
    lp.sx = maxX > 1e-4f ? 1.0f / maxX : 1.0f;
    lp.sy = maxY > 1e-4f ? 1.0f / maxY : 1.0f;
    lp.ox = 0.0f; lp.oy = 0.0f;
    lp.turn_yaw = 0.0f; lp.turn_pitch = 0.0f;
    const float ax = std::atan(maxX), ay = std::atan(maxY);
    lp.declared_fov = {-ax, ax, ay, -ay};
    return lp;
}

// Apply lens scale & shift to Anvil's column-major projection matrix (0x4b67d30 output).
// Preserves Col 2.z, Col 2.w (-1.0), Col 3.z, Col 3.w (0.0).
inline void patch_anvil_projection(float proj[16], const LensParams& lp) {
    proj[0] = lp.sx;
    proj[1] = 0.0f; proj[2] = 0.0f; proj[3] = 0.0f;
    proj[4] = 0.0f;
    proj[5] = lp.sy;
    proj[6] = 0.0f; proj[7] = 0.0f;
    proj[8] = lp.ox;
    proj[9] = lp.oy;
    // proj[10], proj[11], proj[14], proj[15] preserved verbatim!
    proj[12] = 0.0f; proj[13] = 0.0f;
}

// Wide Culling symmetric covering projection (GOTGVR Q.1): zero outer-edge geometry/shadow pop-in!
inline void patch_anvil_wide_culling(float proj[16], const XrFovf& fov, float extraMargin = 1.08f) {
    const float l = std::tan(fov.angleLeft);
    const float r = std::tan(fov.angleRight);
    const float u = std::tan(fov.angleUp);
    const float d = std::tan(fov.angleDown);
    const float maxX = (std::max)(-l, r) * extraMargin;
    const float maxY = (std::max)(u, -d) * extraMargin;
    proj[0] = 1.0f / maxX;
    proj[5] = 1.0f / maxY;
    proj[8] = 0.0f;
    proj[9] = 0.0f;
}

// Playbook A3 §A3.2 self-check: verify frustum corners map to NDC (-1, +1, +1, -1) and center maps to (-ox, -oy).
inline bool verify_projection_corners(const float proj[16], const LensParams& lp, float nearZ) {
    Mat4 p{};
    std::memcpy(p.m, proj, 64);
    auto check = [&](Vec3 pt, float ex, float ey) {
        Vec4 c = mat4_mul_v4(p, {pt.x, pt.y, pt.z, 1.0f});
        if (std::fabs(c.w) < 1e-6f) return false;
        return std::fabs(c.x / c.w - ex) < 1e-3f && std::fabs(c.y / c.w - ey) < 1e-3f;
    };
    return check({lp.tan_l * nearZ, 0.0f, -nearZ}, -1.0f, -lp.oy) &&
           check({lp.tan_r * nearZ, 0.0f, -nearZ},  1.0f, -lp.oy) &&
           check({0.0f, lp.tan_u * nearZ, -nearZ}, -lp.ox,  1.0f) &&
           check({0.0f, lp.tan_d * nearZ, -nearZ}, -lp.ox, -1.0f) &&
           check({0.0f, 0.0f, -nearZ}, -lp.ox, -lp.oy);
}

// Double-precision 4x4 matrix inverse for AFW relative eye transform (DD2VR / ac4vr afw.cpp).
inline bool mat4_invert_d(const double a[16], double out[16]) {
    double inv[16];
    inv[0] = a[5]*a[10]*a[15] - a[5]*a[11]*a[14] - a[9]*a[6]*a[15] + a[9]*a[7]*a[14] + a[13]*a[6]*a[11] - a[13]*a[7]*a[10];
    inv[4] = -a[4]*a[10]*a[15] + a[4]*a[11]*a[14] + a[8]*a[6]*a[15] - a[8]*a[7]*a[14] - a[12]*a[6]*a[11] + a[12]*a[7]*a[10];
    inv[8] = a[4]*a[9]*a[15] - a[4]*a[11]*a[13] - a[8]*a[5]*a[15] + a[8]*a[7]*a[13] + a[12]*a[5]*a[11] - a[12]*a[7]*a[9];
    inv[12] = -a[4]*a[9]*a[14] + a[4]*a[10]*a[13] + a[8]*a[5]*a[14] - a[8]*a[6]*a[13] - a[12]*a[5]*a[10] + a[12]*a[6]*a[9];
    inv[1] = -a[1]*a[10]*a[15] + a[1]*a[11]*a[14] + a[9]*a[2]*a[15] - a[9]*a[3]*a[14] - a[13]*a[2]*a[11] + a[13]*a[3]*a[10];
    inv[5] = a[0]*a[10]*a[15] - a[0]*a[11]*a[14] - a[8]*a[2]*a[15] + a[8]*a[3]*a[14] + a[12]*a[2]*a[11] - a[12]*a[3]*a[10];
    inv[9] = -a[0]*a[9]*a[15] + a[0]*a[11]*a[13] + a[8]*a[1]*a[15] - a[8]*a[3]*a[13] - a[12]*a[1]*a[11] + a[12]*a[3]*a[9];
    inv[13] = a[0]*a[9]*a[14] - a[0]*a[10]*a[13] - a[8]*a[1]*a[14] + a[8]*a[2]*a[13] + a[12]*a[1]*a[10] - a[12]*a[2]*a[9];
    inv[2] = a[1]*a[6]*a[15] - a[1]*a[7]*a[14] - a[5]*a[2]*a[15] + a[5]*a[3]*a[14] + a[13]*a[2]*a[7] - a[13]*a[3]*a[6];
    inv[6] = -a[0]*a[6]*a[15] + a[0]*a[7]*a[14] + a[4]*a[2]*a[15] - a[4]*a[3]*a[14] - a[12]*a[2]*a[7] + a[12]*a[3]*a[6];
    inv[10] = a[0]*a[5]*a[15] - a[0]*a[7]*a[13] - a[4]*a[1]*a[15] + a[4]*a[3]*a[13] + a[12]*a[1]*a[7] - a[12]*a[3]*a[5];
    inv[14] = -a[0]*a[5]*a[14] + a[0]*a[6]*a[13] + a[4]*a[1]*a[14] - a[4]*a[2]*a[13] - a[12]*a[1]*a[6] + a[12]*a[2]*a[5];
    inv[3] = -a[1]*a[6]*a[11] + a[1]*a[7]*a[10] + a[5]*a[2]*a[11] - a[5]*a[3]*a[10] - a[9]*a[2]*a[7] + a[9]*a[3]*a[6];
    inv[7] = a[0]*a[6]*a[11] - a[0]*a[7]*a[10] - a[4]*a[2]*a[11] + a[4]*a[3]*a[10] + a[8]*a[2]*a[7] - a[8]*a[3]*a[6];
    inv[11] = -a[0]*a[5]*a[11] + a[0]*a[7]*a[9] + a[4]*a[1]*a[11] - a[4]*a[3]*a[9] - a[8]*a[1]*a[7] + a[8]*a[3]*a[5];
    inv[15] = a[0]*a[5]*a[10] - a[0]*a[6]*a[9] - a[4]*a[1]*a[10] + a[4]*a[2]*a[9] + a[8]*a[1]*a[6] - a[8]*a[2]*a[5];
    double det = a[0]*inv[0] + a[1]*inv[4] + a[2]*inv[8] + a[3]*inv[12];
    if (std::fabs(det) < 1e-12) return false;
    double id = 1.0 / det;
    for (int i = 0; i < 16; ++i) out[i] = inv[i] * id;
    return true;
}

} // namespace bvr::d3d12
