// Rectangles of lights and reflections: every visible point of the shape must lie inside, and the rectangle must not be much larger. Also shows the old fault.
#include "../src/screenrect.hpp"
#include <cstdio>
#include <cstdlib>
using namespace mod;
static float rnd(float a, float b) { return a + (b - a) * (rand() / float(RAND_MAX)); }
static void lens(float l, float r, float u, float d, float n, float f, bool rev, float* m) { memset(m, 0, 64); m[0] = 2 / (l + r); m[5] = 2 / (u + d); m[8] = -(r - l) / (r + l); m[9] = -(u - d) / (u + d); m[11] = 1; if (!rev) { m[10] = f / (f - n); m[14] = -n * f / (f - n); } else { m[10] = -n / (f - n); m[14] = n * f / (f - n); } }
int main() {
    int bad = 0, out = 0, seen = 0, loose = 0, cutOld = 0, shapes = 0; const float T = 1.386f; float L[3][16], V[3][16]; const float port[4] = {0, 0, 1, 1};
    for (int pass = 0; pass < 2; ++pass) { srand(7);
        lens(1.376f, .839f, .966f, 1.28f, .1f, 1000, pass, L[0]); lens(.839f, 1.376f, .966f, 1.28f, .1f, 1000, pass, L[1]); lens(T, T, .976f, 1.29f, .1f, 1000, pass, L[2]);
        for (int e = 0; e < 3; ++e) { memset(V[e], 0, 64); V[e][0] = V[e][5] = V[e][10] = V[e][15] = 1; V[e][12] = e == 0 ? .032f : e == 1 ? -.032f : 0; V[e][14] = e == 2 ? .023f : 0; if (fabsf(srect::near_of(L[e]) - .1f) > .001f) { ++bad; printf("FAIL nearest distance %f\n", srect::near_of(L[e])); } }
        for (int k = 0; k < 3000; ++k) {
            float M[16]{}; for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) M[i*4+j] = rnd(-2, 2); M[12] = rnd(-8, 8); M[13] = rnd(-5, 5); M[14] = rnd(-3, 15); M[15] = 1; float c[8][3];
            for (int j = 0; j < 8; ++j) { const float s[3] = {j & 1 ? 1.f : -1.f, j & 2 ? 1.f : -1.f, j & 4 ? 1.f : -1.f}; float o[4]; srect::xf(s, M, o); memcpy(c[j], o, 12); }
            float R[3][4]; for (int e = 0; e < 3; ++e) { float vp[16]; srect::mul(V[e], L[e], vp); srect::Range r; srect::add(r, c, vp, .1f); srect::finish(r, port, e < 2 ? .002f : 0, R[e]); }
            bool hit = false, old = false; for (int e = 0; e < 2; ++e) { float vp[16], a[2] = {9, 9}, b[2] = {-9, -9}; int n = 0; srect::mul(V[e], L[e], vp);
                for (int i = 0; i < 1500; ++i) { float s[3] = {rnd(-1, 1), rnd(-1, 1), rnd(-1, 1)}; if (i & 3) s[i % 3] = i & 4 ? 1.f : -1.f; if (i < 900) s[(i / 3) % 3] = i & 8 ? 1.f : -1.f; float w[4], q[4]; srect::xf(s, M, w); srect::xf(w, vp, q); if (q[3] < .1f) continue; const float u = q[0] / q[3] * .5f + .5f, v = .5f - q[1] / q[3] * .5f; if (u < 0 || u > 1 || v < 0 || v > 1) continue;
                    ++n; ++seen; if (u < R[e][0] || v < R[e][1] || u > R[e][0] + R[e][2] || v > R[e][1] + R[e][3]) ++out; if (u < R[2][0] - .002f || u > R[2][0] + R[2][2] + .002f) old = true; const float z[2] = {u, v}; for (int t = 0; t < 2; ++t) { if (z[t] < a[t]) a[t] = z[t]; if (z[t] > b[t]) b[t] = z[t]; } }
                if (n > 900) { hit = true; if (a[0] - R[e][0] > .12f || a[1] - R[e][1] > .12f || R[e][0] + R[e][2] - b[0] > .12f || R[e][1] + R[e][3] - b[1] > .12f) ++loose; } }
            shapes += hit; cutOld += hit && old; }
    }
    printf("%d shapes well in view, %d visible points; outside their rectangle: %d (want 0); rectangles much too large: %d (want under %d)\n", shapes, seen, out, loose, shapes / 10); printf("with one shared rectangle, as before: %d of %d shapes cut off at a side in one eye or both\n", cutOld, shapes);
    bad += out != 0 || loose > shapes / 10 || shapes < 200 || cutOld < shapes / 10; printf(bad ? "FAILED\n" : "all fine\n"); return bad;
}
