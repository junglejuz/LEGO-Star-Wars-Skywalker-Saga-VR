#pragma once
// What the engine hooks learned about one drawn eye; used by the rebuild and DLSS.
#include <cstdint>
struct ID3D11Texture2D; struct ID3D11ShaderResourceView; struct ID3D11DeviceContext; struct ID3D11Device;
namespace mod {
struct EyeCam { float view[16], proj[16], projPlain[16]; float jx, jy; float nearZ, farZ; };   // row vectors; proj with, projPlain without the sub-pixel nudge (jx, jy in pixels)
}
