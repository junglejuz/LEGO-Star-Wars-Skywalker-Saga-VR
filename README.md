<p align="center"><img src="https://cdn.cloudflare.steamstatic.com/steam/apps/920210/capsule_616x353.jpg" alt="LEGO Star Wars: The Skywalker Saga" width="616"></p>

# LEGO Star Wars: The Skywalker Saga VR

A PC VR mod for **LEGO Star Wars: The Skywalker Saga**. You play the game in third person, in native stereo 3D with head tracking. Free, not for sale.

![LEGO Star Wars: The Skywalker Saga in VR](images/vr-gameplay.jpg)

## What it does

- **Native stereo.** The game draws both eyes from the same moment, each for its own lens. Two lighter methods, *Stereo Rebuild* and *OSR*, draw one eye and make the other from it.
- **Head tracking.** Look around and lean. The view stays above the floor, and you can move the camera closer, further, up, down or sideways.
- **Aim with your head.** While you hold aim, the reticle and the shots go where you look. Can be switched off.
- **DLSS.** For NVIDIA RTX cards, with its own memory for each eye. Without it the game's own smoothing is used.
- **HUD in space.** Hearts, studs, map and menus float at a distance and size you choose. Waypoints, icons and enemies' health bars hang at the thing they belong to.
- **Big 3D screen.** Play the whole game in 3D on a screen in the room instead, if you prefer.
- **Settings panel in the headset.** 3D, camera, resolution, HUD, reticle distance and picture effects.
- **Your flat game stays as it is.** VR uses its own copy of the graphics settings. Your saved games are the normal ones.

![Left and right eye](images/stereo-pair.jpg)
*Left and right eye, in one of the title screen scenes.*

## What you need

- **LEGO Star Wars: The Skywalker Saga** on Steam, version 1.0.0.21999217. With any other version the game only shows as a flat screen in VR.
- A PC VR headset and the software you use for PC VR games (for example Virtual Desktop, SteamVR or the Meta Quest Link app).
- An Xbox-style controller, or your VR controllers used as one. There are no motion controls.

Tested on a Quest 3 through Virtual Desktop with an RTX 4070 Ti, using the Native 3D method. This is an early version: Stereo Rebuild, OSR and the SteamVR launcher are included but have not been tested in a headset yet.

## Install

1. Download **LEGOStarWarsVR-0.1.0.zip** from the [latest release](../../releases/latest) and unpack it.
2. Run **Install-LEGOStarWarsVR.bat**. If Windows SmartScreen asks, choose *More info* > *Run anyway*. The installer finds the game, or asks you for its folder, and puts everything in place.
3. Make sure your headset software is the PC's active OpenXR runtime, and connect the headset.
4. Start **Play LEGO Star Wars VR** from the Start menu, or **LEGO Star Wars VR.bat** in the game folder. For SteamVR, use the entry with *(SteamVR)* in its name.

Starting the game from Steam as usual plays it flat, without the mod.

## Controls

| Input | Action |
|---|---|
| Hold both thumbsticks for half a second, or **F10** | Open or close the VR panel |
| **LB / RB** | Change section |
| **D-pad** | Move and adjust |
| **A** / **B** | Choose / back |

**VR controllers** work as an Xbox controller: sticks, triggers and A B X Y as printed, grips = LB / RB, menu button = Start (hold it for Back). For the D-pad, rest your left thumb beside the buttons and push the right stick. No menu button? Press X and Y together.

## Good to know

- Change graphics in the VR panel. Changes made in the game's own graphics menu while in VR are forgotten at the next start.
- Leave **View** > **Cutscenes on the 3D screen** off. In this version it puts the whole game on the screen, not only the cutscenes.
- In vehicles and on mounts the shots follow the game's own aim, so the reticle can sit away from where you look.
- Two-player split screen is not supported in 3D, and there is no first-person view.

## If something is wrong

| Problem | What to do |
|---|---|
| The game starts flat | Start it with **LEGO Star Wars VR.bat**, not from Steam. Check that your headset software is the active OpenXR runtime. |
| It shows only as a flat screen in VR | Check the game version, and that **View** > **3D in the headset** is on. |
| It runs too slowly | **Picture** > **Rendering resolution**: Balanced or Performance. Or try **View** > **3D method** > Stereo Rebuild. |
| The camera moves too much for you | **Camera** > **Keep the view level**: on. |
| The view is off to one side | **Camera** > **Re-centre the view**, or your headset's own recentre. |
| Anything else | See *Reporting a problem* below. |

## Reporting a problem

The mod writes a log every time you play in VR. Only the last two runs are kept, so copy the files **before you start the game again**.

1. Open the game folder: in Steam, right-click the game > *Manage* > *Browse local files*.
2. Go into the `legoswvr` folder and take `legoswvr.log` (the latest run) and `legoswvr.prev.log` (the run before it).
3. If something looks wrong, open the VR panel and choose **Help** > **Snapshot in 3 seconds**, close the panel and look at the problem. The pictures are saved in the newest folder in `legoswvr\captures`.
4. [Open an issue](../../issues/new), say what you saw and where in the game, and attach the logs and pictures. Zip the pictures first.

If the game crashed, there is also a file in `legoswvr\crash`. It is large and holds part of the game's memory, so don't post it publicly. Mention in the issue that you have one.

No log at all means the mod did not run: start the game with **LEGO Star Wars VR.bat**, not from Steam.

## Remove

Run **Uninstall-LEGOStarWarsVR.bat** in the game folder, or *Uninstall LEGO Star Wars VR* in the Start menu.

## Build from source

You need Visual Studio 2022 (C++), CMake, and NVIDIA's [DLSS SDK](https://github.com/NVIDIA/DLSS): put its `include` folder and `nvsdk_ngx_d.lib` into `third_party/ngx/include` and `third_party/ngx/lib`.

```
cmake -S . -B build64 -A x64
cmake --build build64 --config RelWithDebInfo --target legoswvr legoswvr_proxy
```

`tools/Build-Osr.ps1` builds the OSR library from `third_party/osr/src`. `tools/make_package.py` makes the zip.

## Credits and licence

GPL-3.0, see [LICENSE](LICENSE) and [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md). Stereo Rebuild is adapted from GOTGVR by BerZerker96. OSR is a changed build of the renderer from OFXR-Bridge by tig3rmast3r, as adapted in LARP-VR. The mod's core comes from bioshock-vr by mohamad-balouza, and the method for DLSS in each eye from the Luma Framework by Filippo Tarpini. Built with Dear ImGui, MinHook and the Khronos OpenXR SDK.

LEGO Star Wars: The Skywalker Saga and the image at the top belong to their owners (Warner Bros. Games, TT Games, the LEGO Group, Lucasfilm). This is an unofficial fan-made mod.
