#pragma once
// Every saved choice in one table: <data dir>\legoswvr.ini [VR]. Panel rows, commands ("set key value") and code use the same entry.
#include <atomic>
namespace mod {
struct Opt {
    const char* key; float def, lo, hi; bool save; std::atomic<float> v;
    Opt(const char* k, float d, float l, float h, bool s = true);
    float f() const { return v.load(std::memory_order_relaxed); }
    int i() const { const float x = f(); return int(x + (x < 0 ? -.5f : .5f)); }
    bool on() const { return f() != 0; }
    void set(float x);                       // clamped; written to the file shortly after
};
namespace opt {
extern Opt stereo, head, lean, level, worldScale, eyeDist, camSide, camUp, camBack, floorStop, floorGap, headAim, aimDist, cpuCores, cpuUnpin, panelWidth, panelDist, screenDist, screenWidth, dlssOn, dlssPreset, outPercent, sharpTex, hudDist, hudWidth, hudUp, fxDark, fxGlow, fxMirror, fxCorner, fxEdge, fxSoft, fxWater, fxSharp, fxExpo, hudFollow, hudMarkers, renderMode, screen3d, screen3dDist, screen3dWidth, cutScreen, method, rebuildLook;
}
namespace settings {
void load();
void tick();                                 // once per frame: saves a second after the last change
void note_headset(unsigned w, unsigned h);
void window_worked(); void window_again();
void reset();
bool command(const char* args);              // "key value"
}
}
