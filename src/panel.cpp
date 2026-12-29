// The in-headset panel: same sections and rows as the sibling mods, drawn with the shared kit. A row appears only when its feature exists.
#include "panel.hpp"
#include "panel_theme.hpp"
#include "settings.hpp"
#include "stereo.hpp"
#include "paths.hpp"
#include "core/ui/overlay.h"
#include "core/util/log.h"
#include "core/vr/openxr_runtime.h"
#include <windows.h>
namespace vr = bvr::vr;
namespace mod::panel {
namespace {
namespace th = mod::theme;
const char* kTabs[] = {"View", "Camera", "Picture", "HUD & Menus", "Look", "Help", "Tests"};
constexpr int kCount = 7, kQuiet = 6;
int g_tab = 0; bool g_focus = true; char g_note[160]{}; ULONGLONG g_noteAt = 0;
void say(const char* s) { snprintf(g_note, sizeof g_note, "%s", s); g_noteAt = GetTickCount64(); }
void focus() { if (g_focus) { th::request_focus(); g_focus = false; } }
bool toggle(Opt& o, const char* label, const char* desc) { bool b = o.on(); const bool c = th::toggle_row(o.key, label, desc, &b); if (c) o.set(b); return c; }
bool slide(Opt& o, const char* label, const char* desc, const char* fmt, int step = 1) {
    int v = o.i() / step; char f[40]; if (step == 1) snprintf(f, sizeof f, "%s", fmt); else snprintf(f, sizeof f, fmt, o.i());
    const bool c = th::slider_row(o.key, label, desc, &v, int(o.lo) / step, int(o.hi) / step, f); if (c) o.set(float(v * step)); return c;
}
void view() {
    th::begin_card(th::card_w(), th::card_h(), "SECTION 01", "View", "3D, world size and eye distance."); focus();
    toggle(opt::stereo, "3D in the headset", "Off: the game shows as a flat screen in front of you.");
    if (opt::stereo.on()) {
        int m = opt::method.i(); static const char* const names[] = {"Native", "Stereo Rebuild", "OSR"}; static const char* const subs[] = {"Best picture", "Fastest", "Another way to rebuild"};
        if (th::choice_row("vm", "3D method", "Native: the game draws both eyes. Stereo Rebuild: one eye is drawn, the other rebuilt from it; much faster.", names, subs, 3, &m)) opt::method.set(float(m));
        bool w = toggle(opt::screen3d, "Play on a big 3D screen", "The game in 3D on a screen in the room, like a 3D TV. Your head looks around the room, not around the game.");
        if (!opt::screen3d.on()) w |= toggle(opt::cutScreen, "Cutscenes on the 3D screen", "Story scenes play on that screen, the game itself stays around you.");
        if (opt::screen3d.on() || opt::cutScreen.on()) { w |= slide(opt::screen3dDist, "3D screen distance", nullptr, "%d cm"); w |= slide(opt::screen3dWidth, "3D screen width", nullptr, "%d cm"); }
        if (w) stereo::apply_all();
        th::group("SIZE");
        slide(opt::worldScale, "World size", "Lower: the world looks bigger. Higher: a small toy world on a table.", "%d %%");
        slide(opt::eyeDist, "Depth", "How strong the 3D is. 100 % = your own eyes.", "%d %%");
    }
    th::group("FLAT SCREEN");
    bool c = slide(opt::screenDist, "Screen distance", "For videos, and for the whole game when 3D is off.", "%d cm");
    c |= slide(opt::screenWidth, "Screen width", nullptr, "%d cm");
    if (c) vr::set_screen_quad(opt::screenDist.f() * .01f, opt::screenWidth.f() * .01f);
}
void camera() {
    th::begin_card(th::card_w(), th::card_h(), "SECTION 02", "Camera", "Where the camera sits and how it moves."); focus();
    if (th::button_row("rc", "Re-centre the view", "Look straight ahead, then press.", "Re-centre")) { stereo::recentre(); vr::recenter_panel(); say("VIEW RE-CENTRED"); }
    toggle(opt::level, "Keep the view level", "The stick still raises and lowers the camera; only your head looks up and down.");
    toggle(opt::lean, "Lean to look around", "Moving your head moves the camera a little.");
    toggle(opt::headAim, "Aim with your head", "While you hold aim, the reticle and the shots go where you look. The stick still turns you.");
    toggle(opt::floorStop, "Stay above the floor", "The view stops just above the ground, however low the camera goes or you lean.");
    if (opt::floorStop.on()) slide(opt::floorGap, "Height above the floor", "0 = as low as it goes with the floor still whole. Below 0 the ground can open up near you.", "%d cm");
    th::group("CAMERA POSITION");
    slide(opt::camSide, "Left / right", nullptr, "%d cm"); slide(opt::camUp, "Down / up", nullptr, "%d cm"); slide(opt::camBack, "Forward / back", nullptr, "%d cm");
    if (th::button_row("cr", "Camera back to normal", "Saved for the next start.", "Reset")) { opt::camSide.set(0); opt::camUp.set(0); opt::camBack.set(0); say("CAMERA BACK TO NORMAL"); }
}
void picture() {
    th::begin_card(th::card_w(), th::card_h(), "SECTION 03", "Picture", "How sharp the world looks, and how hard the PC works."); focus();
    char t[80]; uint32_t w = 0, h = 0, hw = 0, hh = 0, sw = 0, sh = 0; stereo::picture_size(&w, &h); vr::recommended_eye_size(&hw, &hh); stereo::screen_size(&sw, &sh);
    snprintf(t, sizeof t, sw ? "%u x %u" : "-", sw, sh); th::info_row("Screen resolution, each eye (sent to the headset)", t);
    snprintf(t, sizeof t, w ? "%u x %u" : "-", w, h); th::info_row("Rendering resolution, each eye (drawn by the game)", t);
    snprintf(t, sizeof t, "%.0f per second", stereo::pairs_per_second()); th::info_row("New 3D pictures", t);
    th::group("SHARPNESS");
    toggle(opt::dlssOn, "DLSS", "NVIDIA's sharpening and smoothing, one memory per eye. Off: the game's own smoothing.");
    if (opt::dlssOn.on()) slide(opt::dlssPreset, "DLSS model", "0 = automatic (5: the one tested most in this game).", "%d");
    th::group("RESOLUTION");
    char d[150]; snprintf(d, sizeof d, "The finished picture. 100 %% = what the headset asks for: %u x %u. More is sharper and slower.", hw, hh);
    slide(opt::outPercent, "Screen resolution", d, "%d %%");
    { const int nw = int(hw * opt::outPercent.i() / 100) & ~1, nh = int(hh * opt::outPercent.i() / 100) & ~1; if (sw && nw != int(sw)) { snprintf(t, sizeof t, "%d x %d", nw, nh); th::info_row("Restart the game for the new screen resolution", t); } }
    static const char* const names[] = {"DLAA", "Quality", "Balanced", "Performance", "Ultra Perf."}; char s[5][24]; const char* subs[5]; const double out = sw && hw ? double(sw) / hw : opt::outPercent.i() / 100.;
    auto size = [&](int m, int& x, int& y) { x = int(hw * out * paths::render_share(m)) & ~7; y = int(hh * out * paths::render_share(m)) & ~7; };
    for (int i = 0; i < 5; ++i) { int x, y; size(i, x, y); snprintf(s[i], sizeof s[i], "%d x %d", x, y); subs[i] = s[i]; }
    int m = opt::renderMode.i(), x, y;
    if (th::choice_row("rr", "Rendering resolution", "What the game draws; DLSS turns it into the screen resolution. Left: sharpest. Right: fastest. Changes after a second.", names, subs, 5, &m)) { opt::renderMode.set(float(m)); settings::window_again(); stereo::size_later(); }
    if (paths::big_window_failed()) th::info_row("Limited to the monitor's height", "the last start stopped early; pick a size to try again");
    size(m, x, y); if (w && hw && (abs(x - int(w)) > 8 || abs(y - int(h)) > 8)) { snprintf(t, sizeof t, "%s, %d x %d", names[m], x, y); th::info_row("Changing now, or at the next start", t); }
    if (opt::dlssOn.on()) { static const char* const tn[] = {"Off", "Mild", "Full"}; static const char* ts[] = {"the game's own", "", "for DLSS"}; int k = opt::sharpTex.i(); if (th::choice_row("st", "Sharper textures", "Picks finer textures to suit the finished picture. Mild if fine patterns flicker.", tn, ts, 3, &k)) opt::sharpTex.set(float(k)); }
    th::group("PROCESSOR");
    bool c = toggle(opt::cpuCores, "Use the fastest cores", "AMD X3D: the cores with the big cache. Intel: the performance cores. Other processors are left alone.");
    c |= toggle(opt::cpuUnpin, "Free the game's main job", "The game ties its main job to the first core. On lets it move to a free one.");
    if (c) stereo::apply_cpu();
}
void hud() {
    th::begin_card(th::card_w(), th::card_h(), "SECTION 04", "HUD & Menus", "The game's hearts, studs, map and menus, and this panel."); focus();
    th::group("HEARTS, STUDS, MENUS");
    bool q = slide(opt::hudDist, "Distance", "How far away the game's hearts, studs, texts and menus float.", "%d cm"); q |= slide(opt::hudWidth, "Size", nullptr, "%d cm"); q |= slide(opt::hudUp, "Height", nullptr, "%d cm");
    slide(opt::aimDist, "Reticle distance", "How far away the aiming reticle floats. It keeps its size.", "%d cm", 10);
    q |= toggle(opt::hudFollow, "Follow my head", "On: always in front of you. Off: stays where it is while you look around.");
    toggle(opt::hudMarkers, "Markers in the world", "Waypoints and icons hang at the thing they point at. Off: flat, with the rest of the HUD.");
    if (q) stereo::apply_all();
    th::group("THIS PANEL");
    bool c = slide(opt::panelWidth, "Panel size", nullptr, "%d cm"); c |= slide(opt::panelDist, "Panel distance", nullptr, "%d cm");
    if (c) vr::set_panel_size(opt::panelWidth.f() * .01f, opt::panelDist.f() * .01f);
}
void look() { th::begin_card(th::card_w(), th::card_h(), "SECTION 05", "Look", "Effects that look different in a headset."); focus();
    int n = 0; const stereo::Effect* e = stereo::effects(&n); th::group("EFFECTS");
    for (int i = 0; i < n; ++i) { bool b = stereo::effect_now(i) != 0; if (th::toggle_row(e[i].o->key, e[i].label, e[i].desc, &b)) e[i].o->set(b ? 1.f : 0.f); }
    toggle(opt::fxDark, "Dark picture edges", "The game's dark oval around the picture. In a headset it looks like a mask in front of your eyes.");
    th::note("Motion blur, depth of field and lens dirt are always off in VR: they hurt the eyes in a headset.");
}
void help() {
    th::begin_card(th::card_w(), th::card_h(), "SECTION 06", "Help", "Controls, and saving pictures when something looks wrong."); focus();
    if (th::button_row("sn", "Snapshot now", "Both eyes' pictures. The panel is never in them.", "Save")) { stereo::snapshot(); say("PICTURES SAVED"); }
    if (th::button_row("s3", "Snapshot in 3 seconds", "Close the panel and look at the problem.", "In 3 s")) { stereo::snapshot_later(); say("PICTURES IN 3 SECONDS"); }
    if (th::button_row("rs", "Reset every setting", "Back to how the mod was made.", "Reset")) { settings::reset(); stereo::apply_all(); say("ALL SETTINGS RESET"); }
    th::group("CONTROLS");
    th::info_row("Open or close this panel", "Hold both thumbsticks  /  F10"); th::info_row("Next or previous section", "LB RB  or  LT RT  /  Page Up, Down");
    th::info_row("Move  /  choose  /  back", "D-pad  /  A  /  B"); th::info_row("Change a slider", "D-pad left or right");
}
void tests() {
    th::begin_card(th::card_w(), th::card_h(), "TESTS", "Tests", "For finding faults. Each switch changes the picture at once."); focus();
    stereo::draw_tests(); th::note("%s", stereo::status());
}
void draw(bool) {
    if (const int s = bvr::overlay::take_tab_step()) { g_tab = (g_tab + s + kCount) % kCount; g_focus = true; }
    char r[32]; const float pps = stereo::pairs_per_second(); snprintf(r, sizeof r, "%.0f PER SECOND", pps);
    const th::Chip chips[2] = {{opt::stereo.on() ? "3D ON" : "3D OFF", opt::stereo.on()}, {r, pps > 0}};
    bool ch = false; th::begin("LEGO STAR WARS: THE SKYWALKER SAGA  \xC2\xB7  VR SETTINGS", "SKYWALKER SAGA VR", chips, 2, kTabs, kCount, kQuiet, g_tab, ch, GetTickCount64() * .001);
    if (ch) g_focus = true;
    switch (g_tab) { case 0: view(); break; case 1: camera(); break; case 2: picture(); break; case 3: hud(); break; case 4: look(); break; case 5: help(); break; default: tests(); }
    th::end(GetTickCount64() - g_noteAt < 4000 ? g_note : "");
}
}  // namespace
void install() { bvr::overlay::set_custom_panel([](ImGuiIO& io) { mod::theme::apply(io); }, &draw); }
void draw_facts(char* b, size_t n) {                                       // test: what the panel handed to the graphics card last
    if (!ImGui::GetCurrentContext()) { snprintf(b, n, "no panel yet"); return; } const ImDrawData* d = ImGui::GetDrawData(); int at = snprintf(b, n, "panel lists %d corners %d size %.0f x %.0f", d ? d->CmdListsCount : -1, d ? d->TotalVtxCount : -1, d ? d->DisplaySize.x : 0.f, d ? d->DisplaySize.y : 0.f);
    for (ImTextureData* t : ImGui::GetPlatformIO().Textures) if (at > 0 && at < int(n)) at += snprintf(b + at, n - at, "; font picture %dx%d state %d id %llx unused %d", t->Width, t->Height, int(t->Status), (unsigned long long)t->TexID, t->UnusedFrames);
}
void tab(int n) { g_tab = ((n % kCount) + kCount) % kCount; g_focus = true; }
}
