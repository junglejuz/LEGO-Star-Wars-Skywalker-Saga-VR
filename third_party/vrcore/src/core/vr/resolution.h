#pragma once
// vrcore live VR resolution (framework s10 "live VR resolution slider" rule, 2026-12-09).
// ONE place decides the wanted eye size: the headset's recommended size x a percentage (100 = headset default),
// rounded to whole 8-pixel blocks. The percentage is saved to the launcher ini (EyeScale) the moment it is applied.
// The headset link applies a new size BETWEEN frames on the present thread: it asks the game to draw at that size
// (GameHooks::on_eye_size) and, if the game did, rebuilds the eye images at it. A game without on_eye_size keeps
// drawing at its own size (the value is still saved, and the log says so).
// Panel: draw_controls() is the slider + APPLY + HEADSET DEFAULT row for the panel's first tab. Command: `eyescale <pct>|default`.
#include <cstdint>

namespace bvr::resolution {

constexpr int kMinPct = 50, kMaxPct = 200;

int scale_pct();                  // the applied percentage (loaded from the ini at first use)
void set_scale_pct(int pct);      // apply: save at once, the headset link picks it up before the next frame
uint32_t generation();            // +1 per apply (0 = never changed from the headset default at start)
// The wanted eye size for a headset recommendation; false while the recommendation is unknown.
bool wanted_eye_size(uint32_t recW, uint32_t recH, uint32_t& w, uint32_t& h);
void draw_controls();             // ImGui row (call inside the panel's first tab)
bool command(const char* cmd, const char* args);   // "eyescale"; true = handled

}  // namespace bvr::resolution
