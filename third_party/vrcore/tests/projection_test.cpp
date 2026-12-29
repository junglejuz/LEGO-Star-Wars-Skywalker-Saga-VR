// Checks the projection policy arithmetic with a Quest 3-like shifted eye (no game, no headset).
#include "core/vr/projection_policy.h"
#include <cstdio>
#include <cmath>
using namespace bvr::projection;
static int fails = 0;
static void check(bool ok, const char* what) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++fails; }
int main() {
    // Left eye, Quest 3 style: wider outward (left) than inward, more down than up.
    const Tangents eye = from_angles(-0.942f, 0.698f, 0.768f, -0.890f);
    check(!eye.centred(), "shifted eye is off-centre");
    const Tangents pic = for_caller(Caller::Picture, eye), rec = for_caller(Caller::ViewRecord, eye),
                   occ = for_caller(Caller::Occlusion, eye), cul = for_caller(Caller::Culling, eye, 1.0f);
    check(pic.left == eye.left && rec.right == eye.right && occ.down == eye.down, "picture / view record / occlusion get the exact window");
    check(cul.centred(), "culling window is centred");
    check(cul.left <= eye.left && cul.right >= eye.right && cul.up >= eye.up && cul.down <= eye.down, "culling window covers the exact one");
    check(std::fabs(cul.right - std::tan(0.942f)) < 1e-5f && std::fabs(cul.up - std::tan(0.890f)) < 1e-5f, "covering = max(-l,r), max(u,-d)");
    const Tangents other = from_angles(-0.698f, 0.942f, 0.768f, -0.890f);   // right eye mirrors
    const Tangents pair = covering_pair(eye, other);
    check(pair.centred() && pair.right >= std::tan(0.942f) - 1e-5f, "pair covering covers both eyes");
    float p0, p5, p8, p9;
    off_centre_terms(eye, p0, p5, p8, p9);
    // A point on the exact window's left edge must map to NDC -1: x_ndc = p0 * tan + p8  (tan = left)
    check(std::fabs(p0 * eye.left + p8 - (-1.0f)) < 1e-5f && std::fabs(p0 * eye.right + p8 - 1.0f) < 1e-5f, "off-centre terms map the edges to -1 / +1");
    printf("%s\n", fails ? "PROJECTION TEST FAILED" : "PROJECTION TEST PASS");
    return fails;
}
