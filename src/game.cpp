// LEGO Star Wars: The Skywalker Saga VR (legoswvr) - the game hand-over to the shared core (vrcore).
#include "game/game_api.h"
#include "game/igame_adapter.h"
#include "paths.hpp"
#include "probe.hpp"
#include "stereo.hpp"
#include "test_run.hpp"
#include <windows.h>

namespace mod { bvr::game::IGameAdapter* create_adapter(); }

namespace {
void on_present(IDXGISwapChain* sc) { mod::testrun::tick(); mod::probe::on_present(sc); mod::stereo::on_present(sc); }
struct Register {
    Register() {
        wchar_t exe[MAX_PATH]{}; GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (!wcsstr(exe, L"LEGOSTARWARSSKYWALKERSAGA")) return;
        bvr::game::GameHooks h;
        h.app_name = "LEGOSWVR";
        h.data_dir = mod::paths::data_dir();
        h.log_name = L"legoswvr";
        h.exe_name = L"LEGOSTARWARSSKYWALKERSAGA_DX11.exe";
        h.launch_ini = L"legoswvr\\launch.ini";
        h.ini_section = L"LEGOSWVR";
        h.create_adapter = &mod::create_adapter;
        h.on_present = &on_present;
        bvr::game::set_hooks(h);
        mod::paths::redirect_saves();
        mod::paths::private_config();
    }
} g_register;
}  // namespace
