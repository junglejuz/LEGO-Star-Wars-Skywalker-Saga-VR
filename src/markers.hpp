// HUD markers (waypoints, prompts, enemy icons) in the world: the game's own icon is cut out of the flat HUD layer and hung at its object's real place, per eye.
#pragma once
#include "eye_data.hpp"
#include <d3d11.h>
#include <cstdint>
namespace mod::markers {
struct Set { int n = 0; float at[32][3]; bool bar[32]; int nOff = 0; float off[24][2];  float rows[16]; float tanX = 1, tanY = 1; bool ok = false; };   // rows = the game's own camera (no head) that placed them on the HUD
bool install(uint8_t* base);
void take(Set& s, const float* gameCamRows, float fovV, float shape);      // game thread: this step's markers
int cells(const Set& s, uint32_t w, uint32_t h, float (*out)[4]);          // where this step's icons and bars lie on a HUD layer of this size: middle, half width, half height; returns how many
struct Anchor { float u, v, du, dv; bool off, bar; };                      // where a marker hangs on the layer and how far from it its own pieces may sit; off = at the page's edge (points at something out of sight), stays on the page
int anchors(const Set& s, uint32_t w, uint32_t h, Anchor* out, int max);
extern float keep[4][4];                                                   // ellipses on the layer that lift / draw must never touch (the reticle, when its pieces are not known)
void lift(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* hud, ID3D11RenderTargetView* rtv, const Set& s, ID3D11ShaderResourceView* own = nullptr, bool sorted = false);   // cut the icons out of the HUD layer; sorted: nothing is cut, their pieces already lie on a layer of their own (null = none drawn)
void draw(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* eye, uint32_t w, uint32_t h, const mod::EyeCam& cam, const Set& s, float hudWidthPerMetre);
struct Page { float at[3], right[3], up[3]; bool ok = false; };             // middle, half the width, half the height, in the world
void page(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* eye, uint32_t w, uint32_t h, const mod::EyeCam& cam, ID3D11ShaderResourceView* hud, float band, const Page& p);   // the whole HUD layer as one card
const char* line(); extern float cellSize; extern int show; extern int mode; void dump(); extern bool bars, edges; extern float barW, barH;                 // test switches
}
