// The eyes' lowest height: never under the floor's safe distance, no jumps, lets go when there is no floor.
#include "../src/floor.hpp"
#include <cstdio>
using namespace mod::floors;
int main() {
    int bad = 0; auto ok = [&](bool c, const char* w) { printf("%s %s\n", c ? "ok  " : "FAIL", w); bad += !c; };
    const float t[4] = {1.17f, .713f, .82f, 1.214f}; float worst = 0; int n = 0;
    // every way a head can turn: the hole's lowest corner, worked out point by point, never reaches below "reach"
    for (int y = -80; y <= 80; y += 5) for (int r = -90; r <= 90; r += 5) { const float P = y / 57.3f, R = r / 57.3f, fy = sinf(P), ry = cosf(P) * sinf(R), uy = cosf(P) * cosf(R); float low = 0; for (int i = 0; i < 4; ++i) { const float d = -.2f * (fy + ry * (i & 1 ? t[1] : -t[0]) + uy * (i & 2 ? t[2] : -t[3])); if (d > low) low = d; } const float e = fabsf(low - reach(.2f, fy, ry, uy, t)); if (e > worst) worst = e; ++n; }
    ok(worst < 1e-5f, "room = the lowest corner of the picture, any head turn"); printf("     level look %.3f m, 30 degrees up %.3f, 30 down %.3f; before: always 0.41\n", reach(.2f, 0, 0, 1, t), reach(.2f, .5f, 0, .866f, t), reach(.2f, -.5f, 0, .866f, t)); ok(reach(.2f, 0, 0, 1, t) < .25f, "level look sits lower than before");
    Limit l; ok(l.lift(-5) == 0, "no floor yet: nothing held up"); l.step(true, .22f, .011f); ok(l.have && l.y == .22f, "first answer counts at once"); ok(fabsf(l.lift(-.1f) - .32f) < 1e-5f && l.lift(1.f) == 0, "held up below, free above");
    float was = l.y, jump = 0; for (int i = 0; i < 40; ++i) { l.step(true, .5f, .011f); if (l.y - was > jump) jump = l.y - was; was = l.y; } ok(jump < .07f && l.y > .49f, "a step up is followed without a jump");
    for (int i = 0; i < 200; ++i) l.step(true, .22f, .011f); ok(fabsf(l.y - .22f) < .01f, "and down again");
    l.step(true, 5, .011f); ok(l.y == 5, "a cut to another place counts at once"); for (int i = 0; i < 400; ++i) l.step(false, 5, .011f); ok(!l.have, "no floor any more: let go");
    printf(bad ? "%d FAILED\n" : "all fine\n", bad); return bad != 0;
}
