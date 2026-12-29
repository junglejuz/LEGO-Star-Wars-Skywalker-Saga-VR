// vrcore smoke game: the smallest possible game hand-over. Loaded into any process it starts the core with no
// adapter (flat picture on a screen in VR once the headset part is wired) - used to prove the core builds and links.
#include "game/game_api.h"
namespace {
struct Register {
    Register() {
        bvr::game::GameHooks h;
        h.app_name = "VRCORE-SMOKE";
        h.data_dir = L"VRCORE_SMOKE";
        h.exe_name = nullptr;   // any host
        bvr::game::set_hooks(h);
    }
} g_register;
}
