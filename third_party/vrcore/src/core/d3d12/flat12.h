#pragma once
// vrcore D3D12 flat screen in VR (Phase C, 2026-12-09; from Black Flag Resynced's dx12_hooks.cpp: queue capture,
// Present hooks, init_vr_if_needed, the FLAT / MENU branch of on_present). Pipeline stage 4 for a D3D12 game: the game's
// picture on a screen in VR, paced by the headset, through the core's D3D12 headset link (xr_d3d12).
//
// A D3D12 mod sets GameHooks::graphics = Graphics::D3D12; the framework then installs these hooks instead of the D3D11
// swapchain hooks and does not create the D3D11 OpenXR instance (one OpenXR instance per process).
//   install(): a throw-away D3D12 device + queue + flip swapchain give the vtables -> hooks on IDXGISwapChain::Present,
//              Present1, ResizeBuffers, ResizeBuffers1 and ID3D12CommandQueue::ExecuteCommandLists.
//   The first DIRECT queue the game executes on is the one we copy with (Black Flag: "rescued DIRECT queue").
//   Each game Present (not DXGI_PRESENT_TEST, not a repeat of the same back buffer): open the headset session once,
//   begin the headset frame, copy the back buffer onto the screen layer (submit_flat), game Present with V-sync off.
// Skill: .claude/skills/vrmod-dx12 (stage 4 notes).
#include <cstdint>

struct IDXGISwapChain;
struct ID3D12CommandQueue;

namespace bvr::d3d12::flat {

bool install();
// Game hook run at each accepted Present before the copy (stereo stages plug in here later). Optional.
void set_present_hook(void (*fn)(IDXGISwapChain*));
ID3D12CommandQueue* game_queue();
uint64_t frames_sent();

} // namespace bvr::d3d12::flat
