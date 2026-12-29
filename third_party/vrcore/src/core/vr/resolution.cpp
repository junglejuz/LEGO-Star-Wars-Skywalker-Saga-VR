#include "core/vr/resolution.h"

#include "core/util/config.h"
#include "core/util/log.h"
#include "core/vr/openxr_runtime.h"

#include <imgui.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace bvr::resolution {
namespace {

std::atomic<int> g_pct{0};          // 0 = not loaded yet
std::atomic<uint32_t> g_gen{0};
std::once_flag g_load;
int g_slider = 100;                 // panel slider (not applied until APPLY)

int clamp_pct(int p) { return p < kMinPct ? kMinPct : p > kMaxPct ? kMaxPct : p; }

void load() {
    std::call_once(g_load, [] {
        const int p = clamp_pct(bvr::config::get_int(L"EyeScale", 100));
        g_pct.store(p);
        g_slider = p;
        if (p != 100) {
            g_gen.store(1);   // apply the saved size once the headset's recommendation is known
            BVR_LOG("resolution: saved eye scale %d%% of the headset default", p);
        }
    });
}

}  // namespace

int scale_pct() { load(); return g_pct.load(); }

void set_scale_pct(int pct) {
    load();
    pct = clamp_pct(pct);
    g_pct.store(pct);
    g_slider = pct;
    const bool saved = bvr::config::set_int(L"EyeScale", pct);
    g_gen.fetch_add(1);
    uint32_t rw = 0, rh = 0, w = 0, h = 0;
    bvr::vr::recommended_eye_size(&rw, &rh);
    wanted_eye_size(rw, rh, w, h);
    BVR_LOG("resolution: eye scale %d%% -> %ux%u per eye (headset default %ux%u)%s", pct, w, h, rw, rh,
            saved ? ", saved" : ", SAVE FAILED");
}

uint32_t generation() { load(); return g_gen.load(); }

bool wanted_eye_size(uint32_t recW, uint32_t recH, uint32_t& w, uint32_t& h) {
    w = h = 0;
    if (!recW || !recH) return false;
    const int p = scale_pct();
    w = ((recW * static_cast<uint32_t>(p) / 100u) + 4u) & ~7u;
    h = ((recH * static_cast<uint32_t>(p) / 100u) + 4u) & ~7u;
    if (w < 64) w = 64;
    if (h < 64) h = 64;
    return true;
}

void draw_controls() {
    load();
    uint32_t rw = 0, rh = 0, w = 0, h = 0;
    bvr::vr::recommended_eye_size(&rw, &rh);
    ImGui::TextUnformatted("VR resolution (each eye)");
    ImGui::SetNextItemWidth(260.0f);
    ImGui::SliderInt("##eyescale", &g_slider, kMinPct, kMaxPct, "%d %%");
    g_slider = clamp_pct((g_slider + 2) / 5 * 5);
    const int applied = g_pct.load();
    ImGui::SameLine();
    if (ImGui::Button("APPLY") && g_slider != applied) set_scale_pct(g_slider);
    ImGui::SameLine();
    if (ImGui::Button("HEADSET DEFAULT")) set_scale_pct(100);
    const int shown = g_slider;
    if (rw && rh) {
        w = ((rw * static_cast<uint32_t>(shown) / 100u) + 4u) & ~7u;
        h = ((rh * static_cast<uint32_t>(shown) / 100u) + 4u) & ~7u;
        ImGui::Text("%u x %u per eye%s (headset asks for %u x %u)", w, h, shown != applied ? " after APPLY" : "", rw, rh);
    } else {
        ImGui::TextUnformatted("headset size not known yet");
    }
}

bool command(const char* cmd, const char* args) {
    if (std::strcmp(cmd, "eyescale") != 0) return false;
    if (args && std::strncmp(args, "default", 7) == 0) set_scale_pct(100);
    else if (args && *args) set_scale_pct(std::atoi(args));
    else BVR_LOG("resolution: eye scale %d%%", scale_pct());
    return true;
}

}  // namespace bvr::resolution
