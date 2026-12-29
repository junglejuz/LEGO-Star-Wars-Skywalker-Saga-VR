#pragma once
// vrcore diagnostics (core 0.1, 2026-12-09). The framework's diagnostics standard and SETUP CHECK
// (references/Framework "Warnings_and_Fixes" + "VR_Mod_Framework_Guide" s4; pipeline/phaseA/NOTES.md), built from
// ACBF common.cpp run_setup_check / make_report_folder plus the missing items. Zero per-frame cost: everything runs at
// start, 30 s later, or on its own 60 s thread. Detection only - never changes the player's settings.
#include <string>

namespace bvr::diagnostics {

// SYSTEM line: GPU name / driver / video memory, hardware GPU scheduling (HAGS), Windows Game Mode. Call once at start.
void log_system();

// SETUP CHECK: foreign modules loaded (overlays, injectors, other VR mods), other stand-in DLLs / .asi / ReShade in the
// game folder, the mod installed twice, foreign implicit OpenXR layers enabled (Virtual Desktop's own skipped).
// Problems are logged in ===== frames. Returns the problem count; summary for the panel status line.
int setup_check(std::string& summary);
int problems();                 // last count (panel status line)
const std::string& summary();   // last summary

// Headset facts the setup check needs, from the headset link: called when they become known or change.
// Motion smoothing / half rate: predicted period more than 3 % above the shortest seen. Cropped view: < 75 deg wide.
void note_frame_period(long long periodNs);
void note_eye_fov(float angleLeft, float angleRight);

// HEALTH line every 60 s (own thread): uptime, video memory used vs budget (warning once when over), process memory,
// setup problems. Also re-runs the setup check once 30 s after start (late injectors).
void start_health();

// USER MARK (panel button / command): one clearly visible line so a report can point at the moment.
void user_mark(const char* note);

// "Make a report folder" (panel button / command): <data dir>\report_<date>_<time>\ with the current and previous
// log and the given settings files. Returns the folder (UTF-8), empty on failure.
std::string make_report_folder(const wchar_t* const* extraFiles = nullptr, int extraCount = 0);

// SMOKE TEST (framework s4): one PASS / CHECK line, the first thing to read in a report. The headset link notes four
// checkpoints; the line is written once, when 90 frames with pictures have reached the headset or at the 30 s re-check,
// whichever comes first. It also names ini keys nothing asked for (config::unknown_keys).
enum class Smoke { Instance = 0, Session, EyeImages, Frames, Count };
void smoke_note(Smoke item, bool ok, const char* detail);   // detail: runtime name, image size, reason
void smoke_frame();                                          // one frame with pictures was accepted by the headset
void smoke_report(const char* when);                         // writes the line (once)

// SAFE MODE: the launcher ini key SafeMode=1 (game hand-over section) skips the game adapter and optional hooks, for
// "crashes at start" reports. Read once.
bool safe_mode();

} // namespace bvr::diagnostics
