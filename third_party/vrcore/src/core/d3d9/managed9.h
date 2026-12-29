#pragma once
#include <d3d9.h>
#include <cstdint>
namespace bvr::aa::managed9 {
// Owned classic facade over a native Ex device. The facade preserves managed
// CPU contents; Ex is kept private so the game retains its original API contract.
IDirect3DDevice9* wrap(IDirect3DDevice9Ex*,IDirect3D9* factory=nullptr);
IDirect3DDevice9Ex* native_device(IDirect3DDevice9*);
IDirect3DTexture9* depth_texture(IDirect3DSurface9*);
IDirect3DSurface9* native_surface(IDirect3DSurface9*);
// Read existing owned managed CPU bytes; never locks or reads GPU resources.
void status();                     // heartbeat counters (buffer lock contract, uploads, failed draws)
bool command(const char*);         // aa m9 lenient on|off, dyntwins on|off, status
void configure(bool lenient,bool dynamicTwins);
void set_frame_eye(int eye);      // R24 OCCVIS: eye of the frame being rendered (-1 L, 0 flat, +1 R)
void set_shadow_detail(unsigned k);   // D7 live: sun shadow detail 1..4, rebuilt on the render thread
void set_start_shadow_detail(unsigned k);   // vrcore: the saved ShadowDetail, set before the game creates its device
void set_occ_mode(int mode);       // R24 OCCVIS: 0 off, 1 left-frame zero answers -> visible, 2 all stereo frames
void set_occ_ini(const char* iniPath);   // D10: load OccKeep (pixel shaders whose occlusion answers are never forced)
void set_occ_keep(const char* commaList);
uint64_t cx_add_writes();   // D5f: game writes covering PS c129 so far
bool copy_buffer(IDirect3DDevice9*,IUnknown*,UINT offset,UINT bytes,void* destination);
}
