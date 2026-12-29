// LEGO Star Wars: The Skywalker Saga VR (legoswvr) - the game adapter.
#include "game/igame_adapter.h"
#include "core/framework/command.h"
#include "core/util/log.h"
#include "paths.hpp"
#include "panel.hpp"
#include "probe.hpp"
#include "settings.hpp"
#include "stereo.hpp"
#include "test_run.hpp"
#include "vr_pad.hpp"
#include <windows.h>
#include <cstdlib>
#include <cstring>
#include <imgui.h>

namespace mod {
namespace {
class Adapter final : public bvr::game::IGameAdapter {
public:
    uint32_t capabilities() const override { return up ? bvr::game::CAP_CAMERA_OVERRIDE : 0; }
    bool init(const bvr::pattern_scan::ProcessImage&) override {
        testrun::init();
        settings::load();
        panel::install();
        probe::install();
        up = stereo::install(); stereo::apply_all();
        if (up) {   // VR controllers as an Xbox pad where the VR runtime does not do that itself (Virtual Desktop does): the game's own XInput import, checked in install()
            auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr)); vrpad::install(reinterpret_cast<void**>(base + 0x38daab0));
        }
        bvr::command::enable_present_pump();
        BVR_LOG("LEGOSWVR: adapter up; %s", paths::redirect_status());
        return true;
    }
    void setFov(float) override {}
    void drawDebugUi() override { ImGui::TextWrapped("%s", stereo::status()); }
    bool handleCommand(const char* cmd, const char* args) override {
        if (!strcmp(cmd, "set")) return settings::command(args);
        if (!strcmp(cmd, "paneltab")) { panel::tab(args ? atoi(args) : 0); return true; }
        if (!strcmp(cmd, "testrun")) {
            if (args && strstr(args, "sound")) testrun::set_sound(strstr(args, "on") != nullptr);
            BVR_LOG("%s; %s", testrun::status(), paths::redirect_status());
            return true;
        }
        if (!strcmp(cmd, "vrpad")) { BVR_LOG("vrpad: %s", vrpad::status()); return true; }
        return stereo::command(cmd, args) || probe::command(cmd, args);
    }
private:
    bool up = false;
};
}  // namespace
bvr::game::IGameAdapter* create_adapter() { static Adapter a; return &a; }
}  // namespace mod
