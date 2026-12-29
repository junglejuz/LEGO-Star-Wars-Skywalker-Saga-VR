#pragma once
// The part of the picture a shape in the world can cover, seen through one eye's camera. Row vectors: point * view * lens. Plain arithmetic, no game: tests/rect_test.cpp.
#include <cmath>
#include <cstring>
namespace mod::srect {
struct Range { float lo[2] = {9e9f, 9e9f}, hi[2] = {-9e9f, -9e9f}; bool any = false; };
inline void mul(const float* a, const float* b, float* o) { for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) o[i*4+j] = a[i*4]*b[j] + a[i*4+1]*b[4+j] + a[i*4+2]*b[8+j] + a[i*4+3]*b[12+j]; }
inline void xf(const float* p, const float* m, float* o) { for (int j = 0; j < 4; ++j) o[j] = p[0]*m[j] + p[1]*m[4+j] + p[2]*m[8+j] + m[12+j]; }
inline float near_of(const float* lens) {                       // nearest visible distance, for both ways round a lens can store depth
    const float A = lens[10], B = lens[14], a = A != 0 ? -B / A : -1, b = A != 1 ? B / (1 - A) : -1; float n = 9e9f;
    if (a > 0 && a < n) n = a; if (b > 0 && b < n) n = b; return n < 9e8f ? (n > 1e-3f ? n : 1e-3f) : .05f;
}
// eight corners of any solid without dents. Whatever lies behind the eye is cut off at the nearest visible distance.
inline void add(Range& r, const float c[8][3], const float* vp, float nearW) {
    float q[8][4]; for (int i = 0; i < 8; ++i) xf(c[i], vp, q[i]);
    auto put = [&](float x, float y, float w) { const float v[2] = {x / w, y / w}; for (int k = 0; k < 2; ++k) { if (v[k] < r.lo[k]) r.lo[k] = v[k]; if (v[k] > r.hi[k]) r.hi[k] = v[k]; } r.any = true; };
    for (int i = 0; i < 8; ++i) { if (q[i][3] >= nearW) put(q[i][0], q[i][1], q[i][3]);
        for (int j = i + 1; j < 8; ++j) if ((q[i][3] >= nearW) != (q[j][3] >= nearW)) { const float t = (nearW - q[i][3]) / (q[j][3] - q[i][3]); put(q[i][0] + (q[j][0] - q[i][0]) * t, q[i][1] + (q[j][1] - q[i][1]) * t, nearW); } }
}
// left, top, width, height as shares of the target; port = the part of the target this view fills
inline void finish(const Range& r, const float* port, float margin, float* out) {
    float a[2] = {0, 0}, b[2] = {0, 0};
    if (r.any) { a[0] = r.lo[0] * .5f + .5f; b[0] = r.hi[0] * .5f + .5f; a[1] = .5f - r.hi[1] * .5f; b[1] = .5f - r.lo[1] * .5f; }
    for (int k = 0; k < 2; ++k) { float l = a[k] - margin, h = b[k] + margin; l = l < 0 ? 0 : l > 1 ? 1 : l; h = h < l ? l : h > 1 ? 1 : h; if (margin > 0 && h - l < .002f) { if (l > .998f) l = .998f; h = l + .002f; } out[k] = port[k] + l * port[k+2]; out[k+2] = (h - l) * port[k+2]; }
}
}
