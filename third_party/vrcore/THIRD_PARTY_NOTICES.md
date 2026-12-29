# Third-party notices

Assassin's Creed IV Black Flag VR is built on other people's work. Thank you.

| Project | Licence | Source | Used for |
|---|---|---|---|
| bioshock-vr | MIT (see `LICENSE-bioshock-vr.txt`) | https://github.com/mohamad-balouza/bioshock-vr | the mod's core: OpenXR, hooks, the in-headset menu |
| MinHook | BSD-2-Clause (see `LICENSE-MinHook.txt`) | https://github.com/TsudaKageyu/minhook | function hooking |
| Dear ImGui | MIT (see `LICENSE-ImGui.txt`) | https://github.com/ocornut/imgui | the in-headset VR menu |
| OpenXR SDK (loader) | Apache-2.0 (see `LICENSE-OpenXR.txt`) | https://github.com/KhronosGroup/OpenXR-SDK | talking to the PC VR software |
| Luma Framework (Filippo Tarpini, "Garamond") | custom MIT, credit required (see `LICENSE-luma-framework.md`) | https://github.com/Filoppi/Luma-Framework | the method for per-eye DLSS (jitter, camera motion vectors, sharper textures), first worked out in Luma's Arkham Knight mod |
| NVIDIA NVAPI (public SDK declarations) | MIT (see `LICENSE-NVAPI.txt`) | https://github.com/NVIDIA/nvapi | reading which DLSS model the NVIDIA driver is set to use |
| NVIDIA DLSS (`ac4vr\DLSS\nvngx_dlss.dll`) | NVIDIA RTX SDK licence; © NVIDIA Corporation | https://developer.nvidia.com/rtx/dlss | upscaling and anti-aliasing (optional, NVIDIA RTX graphics cards) |

## GOTGVR (Guardians of the Galaxy VR) - stereo reconstruction - GPL-3.0
`src/core/rebuild/recon.cpp` is adapted (via our ACODVR and AKN mods) from GOTGVR 0.7.29-0.7.32 by BerZerker96, licensed under the
GNU General Public License v3.0 (`LICENSE-GPL-3.0.txt`). Because of it, vrcore and every mod built on it are distributed under
GPL-3.0: ship the source with every build. Decided by the project owner 2026-12-11.
