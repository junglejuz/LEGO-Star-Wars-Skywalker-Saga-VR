#pragma once
// vrcore game hand-over (core 0.1, 2026-12-09). Everything the shared core needs from ONE game, in one table the
// game fills before the core starts (game_api.cpp keeps safe defaults). The core never includes game headers;
// a new mod supplies a GameHooks and an IGameAdapter (igame_adapter.h). Provenance: replaces the direct calls
// AC4VR's core made into game/ac4 (scene::on_present, native::camera, dlss::active/mode, names "AC4VR").
#include <cstdint>

struct IDXGISwapChain;

namespace bvr::game {

struct IGameAdapter;

// One eye's camera as the game drew it (evidence recorders write it next to captures).
struct EyeCamera {
    float view[16]{};        // row-major, engine convention
    float projection[16]{};
    float angles[4]{};       // runtime FOV angles used (left, right, up, down; radians)
    float jitterX{}, jitterY{};
    uint32_t generation{}, width{}, height{};
    int eye{-1};
    bool valid{};
};

struct GameHooks {
    // Names. app_name: OpenXR engine name + log prefix. data_dir: folder under %LOCALAPPDATA%.
    const char* app_name = "VRCORE";
    const wchar_t* data_dir = L"VRCORE";
    // Log file base name in data_dir: <log_name>.log, previous run <log_name>.prev.log.
    const wchar_t* log_name = L"vrmod";
    // Host check: the core starts only inside this exe (nullptr = any exe).
    const wchar_t* exe_name = nullptr;
    // Launcher ini, relative to the exe folder, and its section (RuntimeJson / EarlyXInput keys).
    const wchar_t* launch_ini = L"vrmod\\launch.ini";
    const wchar_t* ini_section = L"VRMOD";
    // Optional subfolder of data_dir for this host (multi-game DLLs); nullptr/empty = flat.
    const wchar_t* (*data_subdir)() = nullptr;

    // LAYERSOFF: keep foreign OpenXR layers (ReShade, OpenXR Toolkit, ...) out of the process (framework Warnings);
    // allow_ofxr_bridge = leave the OFXR Bridge layer in (AC4 ALLOWOFXR panel switch).
    bool layers_off = true;
    bool allow_ofxr_bridge = false;

    // Graphics API of the game's picture: D3D11 (also D3D9 through core/d3d9/hook_in) or D3D12 (core/d3d12/flat12: the
    // framework then installs the D3D12 hooks instead of the D3D11 ones and leaves the OpenXR instance to the D3D12 link).
    enum class Graphics { D3D11, D3D12 };
    Graphics graphics = Graphics::D3D11;
    // D3D12 only: the game installs its own D3D12 / DXGI hooks and headset link (a ported mod with its own stereo Present,
    // e.g. acbfcore = Black Flag VR's code): the framework then skips core/d3d12/flat12 entirely. The adapter's init does it.
    bool game_hooks_d3d12 = false;
    // false = the game keeps its own XInput hooks: the core's input bridge (system XInput hooks) is not installed, so the
    // two never hook the same exports (MinHook refuses a second hook; the order would decide who wins).
    bool core_input = true;
    // Called from DllMain on DLL_PROCESS_DETACH (processExit = the process is ending; then touch no GPU / threads, only
    // files such as restoring a backed-up game ini). Optional.
    void (*on_shutdown)(bool processExit) = nullptr;

    // The game's adapter (engine hooks, camera, panel section). nullptr = core only (flat game in VR).
    IGameAdapter* (*create_adapter)() = nullptr;

    // Per-frame calls (all optional).
    void (*on_present)(IDXGISwapChain*) = nullptr;   // game's own per-present work, before the core's
    bool (*eye_camera)(EyeCamera&) = nullptr;        // camera of the eye being drawn now
    bool (*dlss_active)() = nullptr;
    int (*dlss_mode)() = nullptr;
    // Live VR resolution (core/vr/resolution.h): draw at w x h per eye from now on. Return true if the game did
    // (the core then rebuilds the eye images at that size); nullptr / false = this game has no live size change.
    // Called on the present thread between frames.
    bool (*on_eye_size)(uint32_t w, uint32_t h) = nullptr;
};

// Call once, before the core starts (from the game's registration, e.g. a static initialiser in the game module).
void set_hooks(const GameHooks& hooks);
const GameHooks& hooks();

// Convenience wrappers with defaults.
inline bool eye_camera(EyeCamera& c) { return hooks().eye_camera && hooks().eye_camera(c); }
inline bool dlss_active() { return hooks().dlss_active && hooks().dlss_active(); }
inline int dlss_mode() { return hooks().dlss_mode ? hooks().dlss_mode() : 0; }
inline const wchar_t* data_subdir() { const auto f = hooks().data_subdir; return f ? f() : L""; }

} // namespace bvr::game
