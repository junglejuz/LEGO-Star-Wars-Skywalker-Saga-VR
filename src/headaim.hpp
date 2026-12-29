#pragma once
// Head aiming: while the player aims, the game's own aim is turned to where he looks. headaim_core.hpp = the thinking, headaim.cpp = the game's functions.
#include "headaim_core.hpp"
#include <cstddef>
namespace mod::headaim {
bool install(uint8_t* base);
struct Out { bool on = false, aiming = false; Dir base, view; float off = 0; bool astray = false; };   // on: the eyes stand on "base" instead of the game's camera; off: 0..1, how far "camera further back" follows the look; astray: the game aims beside the look, show the reticle on the game's own line
Out frame(const float* gameCamRows, const float headForward[3], bool allowed, bool level);   // game thread, once per built view
void line(char* b, size_t n); bool command(const char* cmd, const char* a);
}
