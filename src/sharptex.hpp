#pragma once
#include <cstddef>
// Textures picked for the finished picture, not for the smaller one the game draws (DLSS rebuilds edges, never texture detail).
namespace mod::sharptex {
void install();
void scale(float drawnOverFinished);      // each pair; 0 = DLSS off, the game's own choice stays
void begin(); void end();                 // around the drawing of the world, on the drawing thread
void line(char* b, size_t n);
}
