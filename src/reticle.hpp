#pragma once
// Every piece of the HUD goes to its layer whole, as the game draws it: the reticle's, the world markers' and all the rest (the page). Nothing is cut out of the page any more (JJ 2026-12-28: pieces of the page broke off beside a marker).
// The aiming reticle stays whole and at the HUD's own distance: its pieces are recognised one by one as the game draws the HUD and go to a layer of their own, which is never cut up for the world markers.
#include "markers.hpp"
#include <d3d11.h>
#include <atomic>
#include <cstdint>
namespace mod::reticle {
extern std::atomic<int> way;                                               // 2 = own layer (a protected circle whenever no piece is recognised), 1 = circle only, 0 = as before
bool install(uint8_t* base);
bool shown();                                                              // the game shows a reticle now
bool lost();                                                               // a reticle is there, but none of its pieces was ever recognised
bool middle(float xy[2]);                                                  // game thread: where the reticle sits on the page, -1..1, up = +
// drawing thread
void begin_frame(const float (*marks)[4], int n, uint32_t w, uint32_t h, const markers::Anchor* anchors = nullptr, int nAnchors = 0);  // marks: places of the world markers on the layer (u, v, half width, half height)
void begin_pass(); void end_pass();                                        // round one eye's whole drawing: places are only noted here when none can be read from the HUD's own part
void begin_view(const float* viewProj, ID3D11RenderTargetView* own, ID3D11RenderTargetView* ownMarks = nullptr); void end_view();
extern std::atomic<bool> sort; bool sorted(); bool marks_used();             // sort = marker pieces to their own layer; sorted = it worked in this frame (places could be read), so nothing needs cutting; marks_used = some landed there
bool used();                                                               // pieces landed on the own layer in this frame
void circles(float out[4][4]);                                             // what the marker cut-outs must leave alone in this frame: u, v, half width, half height (0 = none)
void before(ID3D11DeviceContext* c, unsigned corners); void after(ID3D11DeviceContext* c);
// the choice alone, for the offline test: du, dv from the nearest reticle place in shares of the layer's width; inMark 0..1 = inside a marker's cut-out; votes > 0 = this material was a reticle's before
bool belongs(float away, float inMark, int& votes);
void note_constants(ID3D11Buffer* b, const void* p, unsigned bytes); void note_place(float x, float y);   // what the hooks call; the offline test calls them itself
void line(char* b, size_t n); bool command(const char* cmd, const char* a);
}
