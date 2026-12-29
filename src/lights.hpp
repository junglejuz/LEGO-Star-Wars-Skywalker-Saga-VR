#pragma once
// The game works out every light once per picture, seen from one camera: place, shadow and the screen rectangle the light is drawn in.
// Both eyes used that one answer (made with our wide middle camera). Here the game's own two functions run once more per eye; what comes
// out different is kept and put into the light's record just before that eye is drawn.
#include <cstdint>
#include <cstddef>
#include <vector>
#include <atomic>
namespace mod::lights {
struct Word { uint8_t* at; uint32_t v[2]; };
struct Head { uint8_t* at; uint64_t v[2]; };                    // a constants block's "still to be uploaded" mark: the first eye uses it up
struct Fix { std::vector<Word> words; std::vector<Head> heads; };
bool install(uint8_t* base);
void begin(void* const snap[2]);                                // game thread, around the building of the main view's record
void end(Fix& out, void* record);
void put(const Fix& f, int eye);                                // render thread, before an eye is drawn
void line(char* b, size_t n);
void rect_line(char* b, size_t n);
extern bool on; extern std::atomic<int> rects;                   // rects: 0 = the middle camera's rectangle for both eyes (as before), 1 = per eye, 2 = no cutting at all (test)
}
