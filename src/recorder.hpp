#pragma once
#include "eye_data.hpp"
#include <d3d11.h>
#include <cstdint>
namespace mod::recorder {
// Test: `record N` keeps the next N pictures of each eye (finished picture, depth, movement, both cameras) in memory, then writes them to <data>\rec\NNN_<eye>.bin for tests/replay_offline.cpp.
extern int want;
void take(ID3D11DeviceContext* ctx, int eye, ID3D11Resource* finished, ID3D11Texture2D* depth, ID3D11Texture2D* motion, const EyeCam cam[2], uint32_t frame);
struct Head { char tag[4]; uint32_t frame, eye, w, h, dw, dh, pad; EyeCam cam[2]; };   // then RGBA w*h, float depth dw*dh, movement (two signed 16-bit) dw*dh
}
