// P0 probe: every upload of the engine's g_CameraState (names from the old geo-11 fix: view, inverse view, projection, view-projection,
// world camera position, ... taa_params, alignmentMatrix[5]) with the code that made it. Observe only.
#include "probe.hpp"
#include "core/gfx/frame_inspector.h"
#include "core/util/log.h"
#include <windows.h>
#include <d3d11.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

namespace mod::probe {
namespace {
struct Cam { float view[16], inv[16], proj[16], vp[16], pos[4], pipePos[4], large[4], pparams[4], ixy[4], uv[4], vpsb[4], taa[4], align[80]; };
static_assert(sizeof(Cam) == 704);
struct Seen { Cam c; unsigned n, bytes; DWORD tid; void* res; void* st[12]; USHORT ns; };
std::mutex g_m; std::vector<Seen> g_frame; std::map<unsigned, unsigned> g_sizes;
std::atomic<int> g_log{0}; std::atomic<unsigned> g_total{0};
uintptr_t g_exe = 0; unsigned g_presents = 0;

bool looks_like_camera(const Cam& c) {
    // inverse view = rigid: rows of the 3x3 have length 1, last column 0 0 0 1; view * inverse view = 1
    for (int r = 0; r < 3; ++r) {
        const float* p = c.inv + r * 4; const float l = p[0]*p[0] + p[1]*p[1] + p[2]*p[2];
        if (!(l > .98f && l < 1.02f) || fabsf(p[3]) > 1e-4f) return false;
    }
    return fabsf(c.inv[15] - 1) < 1e-4f && fabsf(c.view[15] - 1) < 1e-4f;
}
bool tap(ID3D11Resource* dst, void* data, unsigned bytes) {
    if (bytes < 416) return false;
    std::lock_guard l(g_m);
    if (g_log) ++g_sizes[bytes];
    if (bytes != sizeof(Cam)) return false;
    const Cam& c = *static_cast<const Cam*>(data);
    if (!looks_like_camera(c)) return false;
    ++g_total;
    for (auto& s : g_frame) if (!memcmp(&s.c, &c, sizeof c)) { ++s.n; return false; }
    if (g_frame.size() < 128) {
        Seen s{}; s.c = c; s.n = 1; s.bytes = bytes; s.tid = GetCurrentThreadId(); s.res = dst; s.ns = RtlCaptureStackBackTrace(1, 12, s.st, nullptr);
        g_frame.push_back(s);
    }
    return false;
}
void row(const char* n, const float* f, int k) { char b[400]; int o = 0; for (int i = 0; i < k; ++i) o += snprintf(b + o, sizeof b - o, " %.5g", f[i]); BVR_LOG("[cam]    %-8s%s", n, b); }
}  // namespace

void install() { g_exe = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)); bvr::frame_inspector::set_cb_patch(&tap); }

void on_present(IDXGISwapChain*) {
    std::lock_guard l(g_m); ++g_presents;
    if (g_log > 0) {
        BVR_LOG("[cam] ==== present %u: %zu different cameras, %u uploads since start", g_presents, g_frame.size(), g_total.load());
        int k = 0;
        for (auto& s : g_frame) {
            const float* p = s.c.proj;
            BVR_LOG("[cam] #%d x%u buffer %p %u bytes thread %lu  proj [0]%.4f [5]%.4f [8]%.4f [9]%.4f [10]%.6g [11]%.3g [14]%.6g", k++, s.n, s.res, s.bytes, s.tid, p[0], p[5], p[8], p[9], p[10], p[11], p[14]);
            row("inverse", s.c.inv, 16); row("pos", s.c.pos, 4); row("pipepos", s.c.pipePos, 4); row("large", s.c.large, 4); row("pparams", s.c.pparams, 4);
            row("uv", s.c.uv, 4); row("viewport", s.c.vpsb, 4); row("taa", s.c.taa, 4);
            char b[400]; int o = 0; for (int i = 0; i < s.ns; ++i) { const uintptr_t a = uintptr_t(s.st[i]) - g_exe; if (a < 0x7000000) o += snprintf(b + o, sizeof b - o, " %llX", (unsigned long long)a); }
            BVR_LOG("[cam]    stack   %s", o ? b : "(none in the exe)");
        }
        char b[700]; int o = 0; for (auto& [z, n] : g_sizes) if (o < 640) o += snprintf(b + o, sizeof b - o, " %u:%u", z, n);
        BVR_LOG("[cam] uploads by size:%s", o ? b : " none"); g_sizes.clear();
        --g_log;
    }
    g_frame.clear();
}

bool command(const char* cmd, const char* args) {
    if (!strcmp(cmd, "camlog")) { g_log = args && *args ? atoi(args) : 1; return true; }
    return false;
}
void ui() {}
}  // namespace mod::probe
