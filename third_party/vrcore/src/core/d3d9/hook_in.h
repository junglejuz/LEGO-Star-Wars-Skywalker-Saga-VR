#pragma once
// vrcore D3D9 hook-in (Phase C, 2026-12-09; taken from Batman Asylum's d3d9_bridge.cpp native9Ex route).
//
// What it does, in order:
//   the stand-in d3d9.dll asks the mod for Direct3DCreate9 (vrcore_proxy_override, exported from hook_in.cpp)
//   -> we wait for the core to start (framework::state), then create a D3D9Ex factory and wrap it
//   -> the game's CreateDevice becomes CreateDeviceEx + managed9::wrap (managed resources keep working on Ex)
//   -> native9::adopt opens a D3D11 device on the same GPU that shares pictures with the D3D9Ex device
//   -> Present (vtable 17): the back buffer is copied into a shared picture and handed to the core's headset
//      path (d3d11_hook::process_bridge_frame), then the game's own Present runs (V-sync forced off)
//   -> Reset (vtable 16): everything that holds the old back buffer is dropped first.
// A mod enables it once from its game hand-over (before the game creates its device): bvr::d3d9::enable(hooks).
// Skill: .claude/skills/vrmod-dx9/SKILL.md.
#include <d3d9.h>
#include <d3d11.h>

namespace bvr::d3d9 {

struct Hooks {
    // The game's device exists and the D3D11 side is open (bridge = native9 D3D11 device). Install draw hooks here.
    void (*on_device)(IDirect3DDevice9* game, ID3D11Device* bridge) = nullptr;
    // Called at the start of each game Present, before the picture is taken. Return false = do not send this frame.
    bool (*before_send)(IDirect3DDevice9* game) = nullptr;
    // Shared picture slot for this Present (0/1). Stereo mods that draw each eye in its own frame use 0 = left, 1 = right.
    unsigned (*picture_slot)() = nullptr;
    // After the picture went to the headset path (sent = it did).
    void (*after_send)(IDirect3DDevice9* game, bool sent) = nullptr;
    // True = skip the desktop Present for this frame (e.g. the left half of a stereo pair). Only asked when sent.
    bool (*skip_desktop_present)() = nullptr;
    // Before the game's Reset reaches D3D9: drop everything the mod holds that refers to the old back buffer.
    void (*on_reset)(IDirect3DDevice9* game, D3DPRESENT_PARAMETERS* pp) = nullptr;
};

// Call once from the game hand-over. Keeps the stand-in's Direct3DCreate9 replacement linked in.
void enable(const Hooks& hooks = {});
bool enabled();

IDirect3DDevice9* game_device();     // the game's (wrapped) device, or null before CreateDevice
ID3D11Device* bridge_device();       // the shared D3D11 device, or null
unsigned frames_sent();              // game frames handed to the headset path
unsigned failures();                 // bridge failures (each of the first 8 is logged)

// The replacement for Direct3DCreate9 (also reachable through vrcore_proxy_override("Direct3DCreate9")).
IDirect3D9* WINAPI create(UINT sdk);

} // namespace bvr::d3d9
