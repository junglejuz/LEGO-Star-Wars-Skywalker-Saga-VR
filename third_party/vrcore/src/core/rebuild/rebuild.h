#pragma once
// vrcore Stereo Rebuild (written fresh 2026-12-09; design pipeline/phaseA/CORE_DESIGN.md section 4).
//
// The game draws ONE eye; this rebuilds the other eye from that picture + its depth, the other eye's own last real
// frame, and a fill for what no frame has seen. Eight slots run in order; each slot holds swappable methods chosen by
// name (live: `rebuild <slot> <method>`), so a better method replaces one slot without touching the rest. Every
// method is scored on the ground-truth scene (tests/rebuild_test.cpp) before it goes near the headset.
//
//   1 depth   the game's depth -> metres along each eye's axis (all later slots only see metres)
//   2 move    the drawn eye moved to the other eye: nearest-wins splat, colour fetched back with a depth check
//             (edge pixels follow their own colour - no halos)
//   3 real    real pixels first: the other eye's own last real frame, placed by its own depth
//   4 fill    what no frame has seen (first method: background side of the gap)
//   5 seam    clean the filled pixels
//   6 steady  steady over time (placeholder)
//   7 hud     the HUD is never in these pictures; the core lays it as its own layer (contract, no work here)
//   8 sharpen
//
// Conventions: eye poses in one shared space (OpenXR LOCAL: right-handed, -Z forward, +Y up, metres), tangents
// left/right/up/down (left and down negative), pixels with v going down. Output: RGBA16F, rgb = colour in the input's
// space, alpha = where the pixel came from (0 nothing, 1 drawn eye, 2 own last frame, 3 fill).
#include <d3d11.h>
#include <cstdint>
#include <string>

namespace bvr::rebuild {

enum class DepthKind : int {
    Linear = 0,            // already a distance along the axis (game units)
    Standard = 1,          // D3D 0 = near, 1 = far
    Reversed = 2,          // 1 = near, 0 = far
    ReversedInfinite = 3,  // d = near / distance, 0 = infinitely far
};

struct EyeView {
    float pos[3]{};               // metres
    float quat[4]{0, 0, 0, 1};    // x y z w
    float tan[4]{-1, 1, 1, -1};   // left right up down
};

struct Picture {
    ID3D11ShaderResourceView* colour = nullptr;
    ID3D11ShaderResourceView* depth = nullptr;   // single-channel float view of the game's depth
    UINT w = 0, h = 0;
    EyeView view;
};

struct Inputs {
    Picture drawn;                 // required
    Picture history;               // optional: the OTHER eye's own last real frame (colour null = none)
    EyeView other;                 // the eye to rebuild
    UINT out_w = 0, out_h = 0;     // 0 = drawn size
    DepthKind depth_kind = DepthKind::ReversedInfinite;
    float near_z = 0.1f, far_z = 10000.0f;   // game units
    float units_to_m = 1.0f;       // game units -> metres (the eye poses are in metres)
    float sky_m = 1.0e6f;          // anything this far counts as the sky (moves by rotation only)
};

enum Slot : int { kDepth = 0, kMove, kReal, kFill, kSeam, kSteady, kHud, kSharpen, kSlots };
const char* slot_name(int slot);

class Pipeline {
public:
    Pipeline();
    ~Pipeline();
    Pipeline(const Pipeline&) = delete;
    Pipeline& operator=(const Pipeline&) = delete;

    bool create(ID3D11Device* device, std::string* error = nullptr);   // compiles the shaders
    void destroy();
    // Immediate context. Returns the rebuilt eye (RGBA16F view) or null (not created / bad inputs).
    // Leaves the compute stage unbound.
    ID3D11ShaderResourceView* run(ID3D11DeviceContext* c, const Inputs& in);
    ID3D11Texture2D* output_texture() const;

    bool select(int slot, const char* method);
    const char* selected(int slot) const;
    std::string list() const;                 // every slot, its methods, the chosen one, the options
    // "list" | "<slot> <method>" | "reach <px>" | "tol <fraction>" | "sharp <amount>" | "default". Returns a log line.
    std::string command(const char* text);

    float reach_px = 0.0f;        // fill: how far to look for real pixels beside a gap; 0 = auto (1/8 of the width)
    float edge_tol = 0.04f;       // move / real: depth agreement for a colour fetch (fraction of the distance)
    float sharpen = 0.35f;

private:
    struct Impl;
    Impl* m_;
};

}  // namespace bvr::rebuild
