#pragma once
// Which game runs is decided by the game hand-over (game_api.h): exe_name + create_adapter. vrcore 0.1 replaced the
// per-mod exe switch (Forked from BioShock VR, MIT - see LICENSE-bioshock-vr.txt).
namespace bvr::game {
// Data-dir subfolder for this host. Safe before log::init - never logs.
const wchar_t* host_data_subdir();
} // namespace bvr::game
