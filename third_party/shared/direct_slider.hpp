#pragma once
// DIRECTSLIDER (JJ 2026-12-26: "sliders don't work until you click on them first ... they should all move in whole units").
// ImGui's own slider wants to be activated (A) before left / right does anything, and then moves 1 % of its range. Here the highlighted slider takes
// left / right at once: one displayed unit per press (%d = 1, %.1f = 0.1, %.2f = 0.01). Held: the units come faster, never bigger.
// Works on any ImGui 1.90+ panel fed with the usual gamepad / arrow keys. Replaces ImGui::SliderInt / SliderFloat inside a kit; the mouse still drags.
// Test: legoswvr/tests/slider_test.cpp
#include <imgui.h>
#include <imgui_internal.h>
#include <cmath>
#include <cstring>
#include <type_traits>
namespace vrpanel {
inline double unit_of(const char* fmt) {                                   // the smallest step the text can show
    for (const char* p = fmt; p && *p; ++p) if (*p == '%') { if (p[1] == '%') { ++p; continue; } const char* q = p + 1; while (*q && !std::strchr("dfiu.", *q)) ++q; if (*q == '.') return std::pow(10., -(q[1] - '0')); return *q == 'f' ? 1e-3 : 1.; }
    return 1.;
}
struct SliderKeys { ImGuiID held = 0; int dir = 0; double next = 0, since = 0; };
inline SliderKeys& slider_keys() { static SliderKeys k; return k; }
// released: true once when a change is finished (button or mouse let go). holding: a change is going on.
template <typename T>
inline bool direct_slider(const char* label, T* v, T lo, T hi, const char* fmt, bool* released = nullptr, bool* holding = nullptr) {
    ImGuiContext& g = *ImGui::GetCurrentContext(); const ImGuiID id = ImGui::GetID(label); SliderKeys& k = slider_keys(); const T before = *v; const double unit = std::is_same_v<T, int> ? 1. : unit_of(fmt);
    auto clamp = [&](double x) { return T(x < double(lo) ? double(lo) : x > double(hi) ? double(hi) : x); };
    auto by_mouse = [&] { return g.ActiveId == id && g.ActiveIdSource == ImGuiInputSource_Mouse; };
    if (g.ActiveId == id && !by_mouse()) ImGui::ClearActiveID();           // A pressed on it: no "grabbed" state, the buttons keep working
    int dir = 0;
    if (g.NavId == id && !by_mouse()) {
        const ImGuiKey keys[2][3] = {{ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft, ImGuiKey_LeftArrow}, {ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight, ImGuiKey_RightArrow}};
        const bool upDown = ImGui::IsKeyDown(ImGuiKey_GamepadDpadUp) || ImGui::IsKeyDown(ImGuiKey_GamepadDpadDown);   // a slanted push while moving through the list changes nothing
        for (int s = 0; s < 2; ++s) for (int i = 0; i < 3; ++i) {
            ImGui::SetKeyOwner(keys[s][i], id);                            // left / right belong to this slider: they do not move the highlight away
            const ImGuiKeyData* d = ImGui::GetKeyData(keys[s][i]); if (d->Down && (i != 1 || (d->AnalogValue > .6f && !upDown)) && !(i == 0 && upDown)) dir |= 1 << s;
        }
        dir = dir == 2 ? 1 : dir == 1 ? -1 : 0;
    }
    bool done = false;
    if (dir) {
        const double now = g.Time; bool step = false;
        if (k.held != id || k.dir != dir) { k.held = id; k.dir = dir; k.since = now; k.next = now + .35; step = true; }
        else if (now >= k.next) { const double t = now - k.since; k.next = now + (t < 1.2 ? .07 : t < 2.5 ? .03 : 0.); step = true; }
        if (step) *v = clamp((std::floor(double(*v) / unit + .5) + dir) * unit);
    } else if (k.held == id) { k.held = 0; k.dir = 0; done = true; }
    const T stepped = *v; bool ch;
    if constexpr (std::is_same_v<T, float>) ch = ImGui::SliderFloat(label, v, lo, hi, "", ImGuiSliderFlags_NoInput); else ch = ImGui::SliderInt(label, v, lo, hi, "", ImGuiSliderFlags_NoInput);
    if (by_mouse() || (ch && g.ActiveIdSource == ImGuiInputSource_Mouse)) { if (ch) *v = clamp(std::floor(double(*v) / unit + .5) * unit); } else *v = stepped;   // ImGui's own gamepad step is thrown away
    if (released) *released = done || ImGui::IsItemDeactivatedAfterEdit(); if (holding) *holding = dir != 0 || by_mouse(); return *v != before;
}
}
