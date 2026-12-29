// Loads vrcore_smoke.dll into a plain process, waits for the core's start-up thread, prints AA_Identity and exits.
// No game, no headset: proves the DLL loads, the host check passes and framework::init runs without crashing.
#include <windows.h>
#include <cstdio>
int wmain(int argc, wchar_t** argv) {
    const wchar_t* dll = argc > 1 ? argv[1] : L"vrcore_smoke.dll";
    HMODULE m = LoadLibraryW(dll);
    if (!m) { printf("LOAD FAIL %lu\n", GetLastError()); return 2; }
    using IdFn = DWORD(WINAPI*)();
    auto id = reinterpret_cast<IdFn>(GetProcAddress(m, "AA_Identity"));
    if (!id) id = reinterpret_cast<IdFn>(GetProcAddress(m, "_AA_Identity@0"));   // x86 stdcall decoration
    DWORD v = 0;
    for (int i = 0; i < 50 && id && (v = id()) == 0; ++i) Sleep(100);
    const int extraSec = argc > 2 ? _wtoi(argv[2]) : 0;   // optional: stay alive for the health thread
    Sleep(1500 + extraSec * 1000);   // let framework::init finish its hooks
    printf("identity=%lu (1 = core started)\n", v);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), v == 1 ? 0 : 3);   // skip DLL teardown on purpose: a smoke host, not a game
    return 0;
}
