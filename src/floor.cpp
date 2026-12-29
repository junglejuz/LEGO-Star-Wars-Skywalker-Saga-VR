#include "floor.hpp"
#include "core/util/log.h"
#include <windows.h>
#include <MinHook.h>
#include <cstring>
#include <cstdio>
namespace mod::floors {
namespace {
constexpr uintptr_t kRay = 0x143cca0, kFree = 0x14b73f0;         // the game's ray (world, from, way, collector, radius, 5 filters); its camera's "is the way free?" (-, world, from, way): shortens the way to the hit
using RayFn = uint64_t (*)(void*, float*, float*, void*, float, int, int, uint16_t, int, int); using FreeFn = uint8_t (*)(void*, void*, float*, float*);
RayFn o_ray = nullptr; FreeFn g_free = nullptr; thread_local bool t_ours = false;
float g_from[2][3]{}; std::atomic<bool> g_ask{false}; std::atomic<float> g_y{0}; std::atomic<ULONGLONG> g_when{0};
std::atomic<uint32_t> n_asked{0}, n_hit{0}, n_none{0}; float g_part[2]{};
constexpr float kReach = 4.f;
uint64_t h_ray(void* world, float* from, float* way, void* coll, float radius, int a, int b, uint16_t c, int d, int e) {
    if (t_ours) { const int m = mask.load(std::memory_order_relaxed); return o_ray(world, from, way, coll, radius, m ? m : a, b, c, d, e); }
    const uint64_t r = o_ray(world, from, way, coll, radius, a, b, c, d, e);
    if (!world || !g_ask.load(std::memory_order_relaxed) || !g_ask.exchange(false, std::memory_order_acquire)) return r;
    ++n_asked; t_ours = true; float best = -1e30f;
    for (int i = 0; i < 2; ++i) {
        alignas(16) float p[4] = {g_from[i][0], g_from[i][1], g_from[i][2], 1}, w[4] = {0, -kReach, 0, 0}; g_part[i] = -1;
        if (g_free(nullptr, world, p, w)) continue;                                              // nothing below
        const float down = -w[1]; if (!(down > .005f && down < kReach)) continue;                 // begins inside something: says nothing
        g_part[i] = down; if (p[1] - down > best) best = p[1] - down;
    }
    t_ours = false; if (best > -1e29f) { ++n_hit; g_y = best; g_when = GetTickCount64(); } else ++n_none;
    return r;
}
}  // namespace
std::atomic<int> mask{0};
bool install(uint8_t* base) {
    const uint8_t a[] = {0x48,0x8B,0xC4,0x48,0x89,0x58,0x08,0x48,0x89,0x68,0x10,0x48,0x89,0x70,0x18,0x57,0x48,0x81,0xEC,0x90}, b[] = {0x48,0x8B,0xC4,0x57,0x48,0x81,0xEC,0x30,0x01,0x00,0x00,0x48,0xC7,0x44,0x24,0x50};
    if (memcmp(base + kRay, a, sizeof a) || memcmp(base + kFree, b, sizeof b)) { BVR_LOG("[floor] NOT installed: other game version"); return false; }
    g_free = reinterpret_cast<FreeFn>(base + kFree);
    const bool ok = MH_CreateHook(base + kRay, reinterpret_cast<void*>(&h_ray), reinterpret_cast<void**>(&o_ray)) == MH_OK && MH_EnableHook(base + kRay) == MH_OK;
    BVR_LOG("[floor] floor check %s", ok ? "in" : "FAILED"); return ok;
}
void ask(const float cam[3], const float eye[3]) {
    if (!o_ray || g_ask.load(std::memory_order_acquire)) return;                                  // the last question is still open
    memcpy(g_from[0], cam, 12); g_from[1][0] = eye[0]; g_from[1][1] = cam[1]; g_from[1][2] = eye[2]; g_ask.store(true, std::memory_order_release);
}
bool known(float& y) { const ULONGLONG t = g_when; y = g_y; return t && GetTickCount64() - t < 300; }
void line(char* b, size_t n) {
    float y; const bool k = known(y); snprintf(b, n, "floor check: asked %u, found %u, nothing %u; now %s height %.2f; below the game's camera %.2f, below the eyes %.2f (-1 = nothing)", n_asked.load(), n_hit.load(), n_none.load(), k ? "known," : "NOT known, last", y, g_part[0], g_part[1]);
}
}
