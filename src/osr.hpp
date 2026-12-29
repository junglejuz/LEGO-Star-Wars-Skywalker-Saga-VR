#pragma once
// OSR: the third 3D method. One eye is drawn, ofxr_osr.dll (OFXR-Bridge, tig3rmast3r / Elliot Tate, LGPL-3.0, in the form larp-vr ships it; our half-pixel fix from
// nioh3vr/third_party/osr/patch.py) makes the other one from the pictures, their depth and the game's own movement picture. The library is DirectX 12: it gets shared pictures.
#include "eye_data.hpp"
struct ID3D11Resource;
namespace mod::osr {
bool ready(ID3D11Device* dev);                                // loads the library in the background at the first call
// The other eye's picture (size of colour) or null while it warms up. cam[0..1]: both eyes of this frame.
ID3D11ShaderResourceView* run(ID3D11DeviceContext* ctx, int eye, ID3D11Texture2D* colour, ID3D11Texture2D* depth, ID3D11Texture2D* motion, const EyeCam cam[2], float ms);
void forget();
const char* line();
extern int saveCams;                                          // test: write the cameras of the next N pictures (now both eyes, then what each eye had last)
extern float motionSign; extern int objectMotion;
}
