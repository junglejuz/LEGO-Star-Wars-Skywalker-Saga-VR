#pragma once
// Where this mod keeps its files. launch.ini DataDir= (JJ: D:, never C:); empty = <game folder>\legoswvr.
namespace mod::paths {
const wchar_t* data_dir();
double render_share(int mode);                    // 0 DLAA .. 4 Ultra Performance: share of the screen resolution
bool big_window_failed();                         // the last start with a window larger than the monitor never got going: this one fits the monitor
void redirect_saves();   // LEGOSWVR_USERDATA=<folder>: the game's %APPDATA% becomes that folder (test runs use a COPY of the saves)
void private_config();    // the game reads and saves a private PCCONFIG.TXT in VR; the player's own file stays as it is
const char* redirect_status();
}
