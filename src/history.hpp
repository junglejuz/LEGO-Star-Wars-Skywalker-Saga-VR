#pragma once
#include <cstdint>
struct ID3D11Device; struct ID3D11DeviceContext; struct ID3D11Texture2D;
namespace mod::history {
// Pictures the game keeps from one frame to the next (its smoothing, its exposure): one set per eye, so an eye never reads the other's past.
void begin_pass(int eye, bool lastPass, uint32_t frame, bool quiet);   // quiet = the game's own smoothing does nothing (DLSS does it)
void end_pass();
extern uint32_t n_draws; extern bool watch; extern uint32_t n_watched;   // watch: outside our own passes only look whether the game smooths a picture (= a real 3D scene); n_watched counts them
uint32_t smoothings();
extern int hudProbe; extern int probe;                                                       // test: log the constants of the next N object draws into each eye's movement picture
extern bool onMotion;                                                  // the game draws into its movement picture now
bool before_indexed(ID3D11DeviceContext* c, unsigned indices);
extern int objPrev;                                                     // test: moving things in the second eye get their last-frame camera from our own block at this offset (0 = the game's; negative = turned over)
extern const unsigned char* block;                                     // this eye's camera block (starts at 0xd88 of the record)
extern bool onHud;                                                     // the next draws land on our see-through HUD layer: its alpha must say how much of the world is covered
bool before_draw(ID3D11DeviceContext* c, unsigned vertices);
void after_draw(ID3D11DeviceContext* c);
ID3D11Texture2D* motion();                                             // the motion picture the smoothing read in this pass, or null
void line(char* b, size_t n);
extern bool twins, sharedExposure;
}
