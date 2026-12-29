#pragma once
// Head aiming, the thinking part: no game addresses, no graphics (tests/headaim_test.cpp runs it against a made-up game).
//   The game keeps its aim as a direction (its camera rotation component). While the player aims, that direction is set to where he looks; the eyes stand on a base direction of
//   their own ("keep"), which only the stick turns. So the head is never counted twice and the camera's own smoothing never reaches the eyes.
//   Letting go: the follow camera still stands behind the turned aim. It is led back behind "keep" in one eased move, the eyes' base does not turn meanwhile; what is left at the end fades.
#include <cmath>
#include <cstdint>
namespace mod::headaim {
struct Dir { float yaw = 0, pitch = 0; };                                  // yaw = atan2(x, z), pitch up; radians
inline float wrap(float a) { while (a > 3.14159265f) a -= 6.28318531f; while (a < -3.14159265f) a += 6.28318531f; return a; }
inline Dir dir_of(const float* v) { return {atan2f(v[0], v[2]), atan2f(v[1], sqrtf(v[0] * v[0] + v[2] * v[2]))}; }
inline float smooth(float u) { u = u < 0 ? 0 : u > 1 ? 1 : u; return u * u * (3 - 2 * u); }
// the look of a head (forward in the base's own frame: right, up, forward) seen from a base direction
inline Dir look_from(const Dir& b, const float* h) {
    const float cy = cosf(b.yaw), sy = sinf(b.yaw), cp = cosf(b.pitch), sp = sinf(b.pitch);
    const float f[3] = {sy * cp, sp, cy * cp}, r[3] = {cy, 0, -sy}, u[3] = {f[1] * r[2] - f[2] * r[1], f[2] * r[0] - f[0] * r[2], f[0] * r[1] - f[1] * r[0]};
    const float v[3] = {r[0] * h[0] + u[0] * h[1] + f[0] * h[2], r[1] * h[0] + u[1] * h[1] + f[1] * h[2], r[2] * h[0] + u[2] * h[1] + f[2] * h[2]}; return dir_of(v);
}
// Turns the game's aim v (a direction in its own memory) to "want" with the game's own two turns; they change v themselves, or refuse.
//   yaw(angle, figure's forward, up): refuses as a whole when the new aim would lie more than 90 degrees from "forward", or past its own limits; also turns the figure by the same angle.
//   pitch(angle, axis): refuses as a whole past the tilt limits. Refused = half the step, then a quarter ... The sign of a positive angle is learned: a turn that made it worse is taken back.
struct Turned { float left = 0; int refused = 0; bool written = false; };
template <class Yaw, class Pitch> Turned turn_to(float* v, const Dir& want, const float fwd[3], const float up[3], float& signY, float& signP, bool force, Yaw&& yaw, Pitch&& pitch) {
    Turned t; alignas(16) float f[4] = {fwd[0], fwd[1], fwd[2], 0}, u[4] = {up[0], up[1], up[2], 0}; float part = 1;
    for (int i = 0; i < 10; ++i) {
        const float a = dir_of(v).yaw, e = wrap(want.yaw - a); if (fabsf(e) < 2e-4f) break; float s = e * part; s = s > 1.f ? 1.f : s < -1.f ? -1.f : s; yaw(s * signY, f, u); const float did = wrap(dir_of(v).yaw - a), r = wrap(e - did);
        const float c = cosf(did), n = sinf(did), x = f[0] * c + f[2] * n, z = f[2] * c - f[0] * n; f[0] = x; f[2] = z;                    // the figure turned with it
        if (fabsf(did) < 1e-5f) { ++t.refused; part *= .5f; if (part < .1f) break; } else if (fabsf(r) > fabsf(e) + 1e-4f) signY = -signY; }
    if (const float e = wrap(want.yaw - dir_of(v).yaw); force && fabsf(e) > .003f) { const float c = cosf(e), n = sinf(e), x = v[0] * c + v[2] * n, z = v[2] * c - v[0] * n; v[0] = x; v[2] = z; t.written = true; }   // the figure's own limit: the aim goes there all the same
    part = 1; for (int i = 0; i < 10; ++i) {
        const float a = dir_of(v).pitch, e = want.pitch - a; if (fabsf(e) < 2e-4f) break; alignas(16) float ax[4] = {u[1]*v[2] - u[2]*v[1], u[2]*v[0] - u[0]*v[2], u[0]*v[1] - u[1]*v[0], 0};
        pitch(e * part * signP, ax); const float did = dir_of(v).pitch - a; if (fabsf(did) < 1e-5f) { ++t.refused; part *= .5f; if (part < .01f) break; } else if (fabsf(e - did) > fabsf(e) + 1e-4f) signP = -signP; }
    t.left = fabsf(wrap(want.yaw - dir_of(v).yaw)) + fabsf(want.pitch - dir_of(v).pitch); return t;
}
// The aim is an arm from the figure to the point the game's camera looks at, and that camera stands beside and above the figure (0.8 m, 1.1 m). When an aim starts the game ends the arm at the
// first thing in the middle of the screen, 5 m away at least, and turning keeps its length: begun behind cover, the camera (and the shots) looked 9 degrees left of and 13 below the head's look (H11).
// 100 m = the length the game itself takes when nothing is hit. The direction stays. Returns the length it had.
inline float lengthen(float* v, float to) {
    const float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (!(l > 1e-3f) || !(to > l)) return l; const float k = to / l; v[0] *= k; v[1] *= k; v[2] *= k; return l;
}
struct Core {
    enum Phase { Off, Aim, Back, Settle };
    Phase phase = Off; Dir keep, base, trim, view, camera; float hf[3] = {0, 0, 1}; bool allowed = false, level = false;
    uint64_t frameAt = 0, tickAt = 0, aimAt = 0, backAt = 0, settleAt = 0; const void* owner = nullptr; int stepsSinceTick = 0;
    float camPos[3]{}, elevation = 0, elevation0 = 0, u = 0, eased = 0, off = 0; bool elevKnown = false; Dir rest; float settleFor = .3f;
    uint32_t starts = 0, backs = 0, led = 0, cuts = 0; float backTime = .35f; bool lead = true, useTrim = true; float trimMax = .14f;
    bool astray = false; float beside = 0; uint64_t closeAt = 0; uint32_t astrays = 0;   // the game's camera stays beside the look: the reticle must then show where the shots go, not where he looks
    static constexpr float kStep = .35f;                                   // more than 20 degrees in one step is a new camera, not the stick

    // once per built picture, before the eyes are placed. game = the game's own camera; head = the head's forward in the base's frame. Returns true while "base" is not simply the game's camera.
    bool frame(const Dir& game, const float pos[3], const float head[3], bool ok, bool levelOn, float dt, uint64_t now) {
        const float jump = sqrtf((pos[0]-camPos[0])*(pos[0]-camPos[0]) + (pos[1]-camPos[1])*(pos[1]-camPos[1]) + (pos[2]-camPos[2])*(pos[2]-camPos[2])); const bool stale = !frameAt || now - frameAt > 500;
        for (int i = 0; i < 3; ++i) { camPos[i] = pos[i]; hf[i] = head[i]; } allowed = ok; level = levelOn; camera = game; frameAt = now; const Dir own{game.yaw, levelOn ? 0 : game.pitch};
        if (phase != Off && (stale || jump > 8.f)) { phase = Off; ++cuts; }   // a cut to another place: nothing to lead back
        if (phase == Aim && (!ok || now - tickAt > 200)) begin_back(now);
        if (phase == Back && ((u >= 1 && fabsf(wrap(game.yaw - keep.yaw)) < .026f) || now - backAt > uint64_t(backTime * 1000) + 700 || !ok)) {
            phase = Settle; settleAt = now; rest = {wrap(keep.yaw - own.yaw), keep.pitch - own.pitch}; settleFor = .25f + (fabsf(rest.yaw) + fabsf(rest.pitch)) * .5f; }
        if (phase == Settle) { const float s = smooth(float(now - settleAt) * .001f / settleFor); base = {wrap(own.yaw + rest.yaw * (1 - s)), own.pitch + rest.pitch * (1 - s)}; if (s >= 1) phase = Off; }
        if (phase == Aim || phase == Back) base = {keep.yaw, levelOn ? 0 : keep.pitch};
        if (phase == Off) base = own;
        const Dir was = view; view = look_from(base, hf);
        if (phase == Aim && useTrim && now - aimAt > 500) {                // the game's camera looks past a shoulder: a small steady difference is taken out slowly, only while the head is still
            const float still = fabsf(wrap(view.yaw - was.yaw)) + fabsf(view.pitch - was.pitch), ey = wrap(view.yaw - game.yaw), ep = view.pitch - game.pitch;
            if (still < .004f && fabsf(ey) < trimMax + .03f && fabsf(ep) < trimMax + .03f) { const float k = dt > .1f ? .1f : dt; trim.yaw += ey * k / .3f; trim.pitch += ep * k / .3f; auto lim = [&](float& x) { x = x < -trimMax ? -trimMax : x > trimMax ? trimMax : x; }; lim(trim.yaw); lim(trim.pitch); }
        }
        beside = phase == Aim ? sqrtf(wrap(view.yaw - game.yaw) * wrap(view.yaw - game.yaw) * cosf(view.pitch) * cosf(view.pitch) + (view.pitch - game.pitch) * (view.pitch - game.pitch)) : 0;
        if (phase != Aim || beside < .035f) { closeAt = now; astray = false; } else if (beside < .07f && !astray) closeAt = now; else if (!astray && now - closeAt > 800) { astray = true; ++astrays; }
        const float to = phase == Aim ? 1.f : 0.f, d = dt / .25f; off += to > off ? (to - off < d ? to - off : d) : (off - to < d ? to - off : -d);   // "camera further back" goes along the aim while aiming
        return phase != Off;
    }
    // once per step of the aiming component, after the game's own part. before / after = its direction round that part. Returns true when it must be turned to "want".
    bool tick(const void* self, const float before[3], const float after[3], uint64_t now, Dir& want) {
        if (!allowed || !frameAt || now - frameAt > 250) return false;
        const float n = after[0]*after[0] + after[1]*after[1] + after[2]*after[2]; if (!(n > 1e-6f)) return false;
        if (phase == Aim && owner && owner != self && now - tickAt < 150) return false;   // a second player's
        if (phase != Aim) { phase = Aim; owner = self; keep = base; trim = {}; aimAt = closeAt = now; astray = false; elevation0 = elevation; ++starts; }
        else { const Dir a = dir_of(before), b = dir_of(after); const float y = wrap(b.yaw - a.yaw), p = b.pitch - a.pitch; if (owner == self && before[0]*before[0] + before[2]*before[2] > 1e-6f) { if (fabsf(y) < kStep) keep.yaw = wrap(keep.yaw + y); if (!level && fabsf(p) < kStep) { keep.pitch += p; keep.pitch = keep.pitch < -1.2f ? -1.2f : keep.pitch > 1.2f ? 1.2f : keep.pitch; } } owner = self; }
        tickAt = now; stepsSinceTick = 0; const Dir v = look_from({keep.yaw, level ? 0 : keep.pitch}, hf); want = {wrap(v.yaw + trim.yaw), v.pitch + trim.pitch}; return true;
    }
    void begin_back(uint64_t now) { phase = Back; backAt = now; u = eased = 0; ++backs; }
    // the follow camera's step: place = where it wants to stand (changed here), target = what it stands behind, shown = where it stood in the last picture
    float yawBefore = 0; bool mine = false;
    void follow_before(float place[3], const float target[3], const float shown[3], float dt, uint64_t now) {
        const float gx = shown[0]-camPos[0], gy = shown[1]-camPos[1], gz = shown[2]-camPos[2]; mine = frameAt && now - frameAt < 250 && gx*gx + gy*gy + gz*gz < 2.25f; if (!mine) return;
        if (phase == Aim && ++stepsSinceTick > 2 && now - tickAt > 40) begin_back(now);
        float x = place[0]-target[0], y = place[1]-target[1], z = place[2]-target[2]; const float flat = sqrtf(x*x + z*z), len = sqrtf(flat*flat + y*y); if (flat < .05f) { mine = false; return; }
        const float el = atan2f(y, flat); if (phase == Off) { elevation = el; elevKnown = true; }
        if (phase == Back && lead && u < 1) {
            u += dt / backTime; const float s = smooth(u), k = u >= 1 ? 1.f : (s - eased) / (1 - eased); eased = s; ++led;
            const float a = wrap(keep.yaw - atan2f(-x, -z)) * k, e = elevKnown ? el + (elevation0 - el) * k : el, c = cosf(a), n = sinf(a), X = (x * c + z * n) / flat, Z = (z * c - x * n) / flat;
            place[0] = target[0] + X * len * cosf(e); place[1] = target[1] + len * sinf(e); place[2] = target[2] + Z * len * cosf(e); x = place[0]-target[0]; z = place[2]-target[2];
        } else if (phase == Back) u += dt / backTime;
        yawBefore = atan2f(-x, -z);
    }
    void follow_after(const float place[3], const float target[3]) {       // the stick turns the follow camera again: the eyes go with it at once
        if (!mine || phase != Back) return; const float y = wrap(atan2f(target[0]-place[0], target[2]-place[2]) - yawBefore); if (fabsf(y) < .1f) keep.yaw = wrap(keep.yaw + y);
    }
};
}
