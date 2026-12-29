#include "framework.h"

#include "core/util/log.h"

#include <windows.h>
#include <atomic>
#include <string>
#include "core/util/file_hash.h"
#include "game/game_api.h"
namespace { std::atomic<DWORD> identity{0}; std::string exeHash; }
extern "C" __declspec(dllexport) DWORD WINAPI AA_Identity() { return identity.load(); }

namespace {

DWORD WINAPI InitThread(LPVOID) {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    auto* name = wcsrchr(path, L'\\');
    const wchar_t* exe = name ? name + 1 : path;
    // Host check from the game hand-over (game_api.h): any other exe stays flat. The game's engine addresses are
    // checked by signature in its own module, so the hash is only logged.
    const wchar_t* want = bvr::game::hooks().exe_name;
    if (want && _wcsicmp(exe, want) != 0) {
        OutputDebugStringA("[vrcore] host exe does not match the game hand-over; VR not started\n");
        identity.store(2); return 0;
    }
    // Hooks first, fingerprint after (2026-12-11): hashing a large exe (Black Flag 479 MB) took long enough that the game could
    // create its window / device before the hooks were in. The hash is only logged.
    identity.store(1);
    bvr::framework::init();
    exeHash = bvr::util::HashFile(path);
    BVR_LOG("[identity] %s exe: %ls sha256 %s", bvr::game::hooks().app_name, exe, exeHash.c_str());
    return 0;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        // All real work happens off the loader lock.
        HANDLE thread = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread);
    } else if (reason == DLL_PROCESS_DETACH) {
        BVR_LOG("shutdown: DLL_PROCESS_DETACH (orderly process exit)");
        if (auto fn = bvr::game::hooks().on_shutdown) fn(reserved != nullptr);
    }
    return TRUE;
}
