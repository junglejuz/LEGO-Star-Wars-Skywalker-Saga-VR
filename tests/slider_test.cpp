// The panel's sliders with made-up button presses: no game, no headset, no graphics card.
#if __has_include("../../shared/direct_slider.hpp")
#include "../../shared/direct_slider.hpp"
#else
#include "../third_party/shared/direct_slider.hpp"
#endif
#include <cstdio>
int a = 50, b = 300; float f = 1.f; bool relA = false; int released = 0, bad = 0;
void frame(double dt = 1 / 90.) {
    ImGuiIO& io = ImGui::GetIO(); io.DeltaTime = float(dt); ImGui::NewFrame(); ImGui::SetNextWindowPos({0, 0}); ImGui::SetNextWindowSize({900, 600}); ImGui::Begin("w", nullptr, ImGuiWindowFlags_NoDecoration);
    static int n = 0; auto one = [&](const char* id) { if (n < 3 && !strcmp(id, "a")) { ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow()); ImGui::SetNavCursorVisible(true); } };
    vrpanel::direct_slider<int>("a", &a, 0, 100, "%d %%", &relA); one("a"); released += relA; ImGui::SameLine(); ImGui::InvisibleButton("side", {60, 20}, ImGuiButtonFlags_EnableNav);
    vrpanel::direct_slider<int>("b", &b, 100, 1000, "%d cm"); vrpanel::direct_slider<float>("f", &f, 0.f, 4.f, "%.2f m"); ++n; ImGui::End(); ImGui::Render();
}
void key(ImGuiKey k, bool d, float an = 1) { ImGuiIO& io = ImGui::GetIO(); if (k == ImGuiKey_GamepadLStickLeft || k == ImGuiKey_GamepadLStickRight) io.AddKeyAnalogEvent(k, d, d ? an : 0); else io.AddKeyEvent(k, d); }
void press(ImGuiKey k, int frames = 5, float an = 1) { key(k, true, an); for (int i = 0; i < frames; ++i) frame(); key(k, false); for (int i = 0; i < 4; ++i) frame(); }
void is(const char* what, double got, double want) { const bool ok = std::fabs(got - want) < 1e-4; bad += !ok; printf("%s %-62s %g (want %g)\n", ok ? "ok  " : "FAIL", what, got, want); }
int main() {
    ImGui::CreateContext(); ImGuiIO& io = ImGui::GetIO(); io.IniFilename = nullptr; io.DisplaySize = {900, 600}; io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad; io.BackendFlags |= ImGuiBackendFlags_HasGamepad | ImGuiBackendFlags_RendererHasTextures; io.ConfigInputTrickleEventQueue = false;
    for (int i = 0; i < 6; ++i) frame();
    press(ImGuiKey_GamepadDpadRight); is("right, never clicked", a, 51); press(ImGuiKey_GamepadDpadLeft); press(ImGuiKey_GamepadDpadLeft); is("left twice", a, 49); is("changes reported as finished", released, 3);
    press(ImGuiKey_GamepadLStickRight); is("stick right", a, 50); press(ImGuiKey_GamepadLStickRight, 5, .4f); is("stick barely touched", a, 50);
    press(ImGuiKey_GamepadFaceDown); press(ImGuiKey_GamepadDpadRight); is("A first, then right", a, 51);
    { int last = a, most = 0; key(ImGuiKey_GamepadDpadLeft, true); for (int i = 0; i < 360; ++i) { frame(); if (last - a > most) most = last - a; last = a; } key(ImGuiKey_GamepadDpadLeft, false); for (int i = 0; i < 4; ++i) frame(); is("held 4 s: biggest single move", most, 1); is("held 4 s: reaches the end and stays", a, 0); }
    press(ImGuiKey_GamepadDpadDown); press(ImGuiKey_GamepadDpadRight); is("down, right: second slider, range 900", b, 301); is("  first one untouched", a, 0);
    key(ImGuiKey_GamepadLStickRight, true, .8f); press(ImGuiKey_GamepadDpadDown); key(ImGuiKey_GamepadLStickRight, false); for (int i = 0; i < 4; ++i) frame(); is("slanted push while moving down", b, 301);
    { const float f0 = f; press(ImGuiKey_GamepadDpadRight); is("third slider: one hundredth", f, std::floor(f0 * 100 + .5) / 100 + .01); }
    { b = 300; press(ImGuiKey_GamepadDpadUp); key(ImGuiKey_GamepadDpadRight, true); int n = 0; while (b < 1000 && n < 2000) { frame(); ++n; } key(ImGuiKey_GamepadDpadRight, false); printf("     300 to 1000 by holding: %.1f s\n", n / 90.); bad += b != 1000; }
    printf(bad ? "%d FAILED\n" : "all fine\n", bad); return bad;
}
