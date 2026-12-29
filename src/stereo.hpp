#pragma once
#include "settings.hpp"
#include <cstdint>
struct IDXGISwapChain;
namespace mod::stereo {
bool install();                              // engine hooks (game version checked first)
void on_present(IDXGISwapChain*);
bool command(const char* cmd, const char* args);
const char* status();
void recentre(); void apply_cpu(); void apply_all(); // The game's own effect switches (one byte each in its options object, read every frame). -1 = the player's own choice stays.
struct Effect { Opt* o; int at; const char *label, *desc; }; const Effect* effects(int* n); int effect_now(int i);
void snapshot(); void snapshot_later(); void draw_tests();
float pairs_per_second();                    // real new 3D pictures
void picture_size(uint32_t* w, uint32_t* h);
void screen_size(uint32_t* w, uint32_t* h);      // the finished picture of one eye
void size_later();                               // the chosen rendering resolution, a moment after the last choice
}
