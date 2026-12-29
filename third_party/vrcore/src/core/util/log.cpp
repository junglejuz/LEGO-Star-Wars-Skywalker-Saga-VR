#include "game/game_api.h"
#include "log.h"

#include <windows.h>
#include <shlobj.h>
#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace bvr::log {
namespace {

std::mutex g_mutex;
FILE* g_file = nullptr;
wchar_t g_dataDir[MAX_PATH] = {};

} // namespace

void init(const wchar_t* subdir) {
    std::lock_guard lock(g_mutex);
    if (g_file) return;

    wchar_t local[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, local)))
        return;
    // 2026-12-25 (legoswvr): a full path ("D:\\...") is used as it is, so a mod can keep its files off C:.
    const wchar_t* dd = bvr::game::hooks().data_dir;
    if (dd && dd[0] && dd[1] == L':') wcscpy_s(g_dataDir, dd);
    else swprintf_s(g_dataDir, L"%s\\%s", local, dd);
    CreateDirectoryW(g_dataDir, nullptr);
    if (subdir && subdir[0]) {
        wchar_t withSub[MAX_PATH];
        swprintf_s(withSub, L"%s\\%s", g_dataDir, subdir);
        wcscpy_s(g_dataDir, withSub);
        CreateDirectoryW(g_dataDir, nullptr);
    }

    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%s\\%s.log", g_dataDir, bvr::game::hooks().log_name);

    // Keep ONE generation of history. The log is truncated on every launch, so
    // a user who crashes and then relaunches to check something destroys the
    // only evidence - which is exactly what happened to the first external
    // crash report of session 23 (they sent a later, healthy run by mistake and
    // it cost a session to untangle). Now the crashing run survives as
    // ac4vr.prev.log until the launch after next.
    wchar_t prev[MAX_PATH];
    swprintf_s(prev, L"%s\\%s.prev.log", g_dataDir, bvr::game::hooks().log_name);
    MoveFileExW(path, prev, MOVEFILE_REPLACE_EXISTING); // no-op on first run

    // _SH_DENYNO so tools/tail-log.ps1 can follow the file while the game runs
    // (fopen_s-style opens deny all sharing).
    g_file = _wfsopen(path, L"w", _SH_DENYNO);
}

const wchar_t* data_dir() {
    return g_dataDir;
}

void write(const char* fmt, ...) {
    char message[2048];
    va_list args;
    va_start(args, fmt);
    vsnprintf_s(message, _TRUNCATE, fmt, args);
    va_end(args);

    SYSTEMTIME st;
    GetLocalTime(&st);

    std::lock_guard lock(g_mutex);
    if (g_file) {
        fprintf(g_file, "[%02u:%02u:%02u.%03u] %s\n",
                st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, message);
        fflush(g_file); // the process may die at any moment — never lose lines
    }
    char dbg[2100];
    sprintf_s(dbg, "[%s] %s\n", bvr::game::hooks().app_name, message);
    OutputDebugStringA(dbg);
}

} // namespace bvr::log
