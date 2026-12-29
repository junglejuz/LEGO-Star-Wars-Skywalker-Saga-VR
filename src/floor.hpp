#pragma once
// Keeps the eyes above the floor. The game stops its own camera there, but we move the eyes on from that camera (back / up, and the player's head).
// How far down the floor is, the game answers itself: right after one of its own "is something in the way" checks (right thread, world alive) we ask one more, straight down.
#include <cstdint>
#include <cstddef>
#include <cmath>
#include <atomic>
namespace mod::floors {
struct Limit {                                                   // the lowest height an eye may have; follows the floor without jumps
    float y = 0; bool have = false;
    void step(bool known, float want, float dt) {
        if (!known) { if (have) { y -= 2.f * dt; if (y < want - 4) have = false; } return; }   // no floor found any more: let go slowly (want = the camera's height)
        if (!have || fabsf(want - y) > .8f) { y = want; have = true; return; }                  // first answer, or a cut to another place
        y += (want - y) * (1.f - expf(-dt / (want > y ? .05f : .25f)));
    }
    float lift(float at) const { return have && at < y ? y - at : 0; }
};
// Nothing nearer than nearZ is drawn, so with less room the floor is cut open. How far down that hole reaches for one eye, the way it looks right now:
// fy, ry, uy = the heights of its forward, right and up directions; t = the picture's edges left, right, up, down.
inline float reach(float nearZ, float fy, float ry, float uy, const float t[4]) { const float side = ry > 0 ? t[0] * ry : -t[1] * ry, tall = uy > 0 ? t[3] * uy : -t[2] * uy, d = (side + tall - fy) * nearZ; return d > 0 ? d : 0; }
bool install(uint8_t* base);
void ask(const float cam[3], const float eye[3]);                // game thread, once per picture: where to look next
bool known(float& y);                                            // the highest floor under the camera and under the eyes; false = none found lately
void line(char* b, size_t n);
extern std::atomic<int> mask;                                    // 0 = as the game's camera asks; test: 1..255 = other kinds of things
}
