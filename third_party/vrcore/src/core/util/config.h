#pragma once
// vrcore settings helper (2026-12-09, framework logging standard s4 "config validation"). Every ini read of the core goes
// through here, so the SMOKE TEST line can name keys that are in the player's ini but that the code never asks for
// (typos, settings from an older version). A game module reading keys its own way calls note_known() for them.
// Defaults: the launcher ini (<exe dir>\<GameHooks::launch_ini>) and its section (GameHooks::ini_section).
#include <string>

namespace bvr::config {

std::wstring launch_ini_path();

int get_int(const wchar_t* key, int def, const wchar_t* section = nullptr, const wchar_t* ini = nullptr);
float get_float(const wchar_t* key, float def, const wchar_t* section = nullptr, const wchar_t* ini = nullptr);
std::wstring get_string(const wchar_t* key, const wchar_t* def, const wchar_t* section = nullptr, const wchar_t* ini = nullptr);
// Saves at once (framework: settings changed in the panel are saved immediately). Returns false if the write failed.
bool set_int(const wchar_t* key, int value, const wchar_t* section = nullptr, const wchar_t* ini = nullptr);

void note_known(const wchar_t* key, const wchar_t* section = nullptr, const wchar_t* ini = nullptr);
// Keys present in any ini read so far that nothing asked for: "section.key, ..." (at most `max` names; "" = none).
std::string unknown_keys(int max = 12);

}  // namespace bvr::config
