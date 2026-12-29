#include "game/adapter_registry.h"
#include "game/game_api.h"
#include "game/igame_adapter.h"
#include "core/hooks/pattern_scan.h"
#include "core/util/log.h"
namespace bvr::game {
namespace { IGameAdapter* current = nullptr; }
const wchar_t* host_data_subdir() { return data_subdir(); }
void init_adapter() {
    const auto create = hooks().create_adapter;
    if (!create) { BVR_LOG("game: no adapter in the game hand-over - core only"); return; }
    current = create();
    if (!current) return;
    pattern_scan::ProcessImage image{};
    if (pattern_scan::capture_main_module(image)) current->init(image);
}
IGameAdapter* adapter() { return current; }
} // namespace bvr::game
