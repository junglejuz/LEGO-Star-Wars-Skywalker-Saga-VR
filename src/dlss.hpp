#pragma once
#include "eye_data.hpp"
namespace mod::dlss {
struct In { ID3D11Texture2D *colour, *depth, *motion; EyeCam cam; uint32_t w, h, outW, outH, frame; bool reset; };
bool ready(ID3D11Device* dev);               // starts the NVIDIA library the first time (about a second): drawing thread only, called at the first picture
ID3D11ShaderResourceView* run(ID3D11DeviceContext* c, int eye, const In& in);   // null = not available, show the plain picture
void restart();
const char* line();
extern int preset;                           // 0 = NVIDIA's own choice
extern float mvSign; extern int test, stat, save, blank;  extern bool plain, keepCb, net, swapState; void forget_safe();   // plain: the sub-pixel nudge is taken out of the game's movement picture
}
