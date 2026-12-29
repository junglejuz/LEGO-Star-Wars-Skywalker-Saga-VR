#pragma once
// CTXTWIN (AC4VR 2026-11-27, fake headset with OFXR Bridge loaded: all 18 inspector hooks "installed" but 0 draws seen, HUD sheet 0x0,
// markers painted flat into the eyes). D3D11 rewrites the immediate context's function table in place (it lives inside the context
// object) when its state changes. Seen: multithread protection switched on (OFXR Bridge ~4 s in: DrawIndexed 593DCAA0 -> 593DB0C0 =
// "enter the device lock, INLINED DrawIndexed, leave" - never reaches our hook), and without OFXR a third, unprotected table ~50 s into
// play (593DC4C0: a wrapper that forwards to the plain function). AKN (Arkham Knight): 19 slots swapped for ONE frame every 2-10 s.
// Dead ends: v1 toggled protection to read the tables -> a third table live, stereo 0 pairs/s + crash. v3 hooked each new function with
// the same detour and pointed the detour's original at it -> the forwarding wrapper re-entered our plain hook = endless recursion, game
// gone silently (re/ac4vr_ctxtwin3_recursion_death.log).
// v2/v4: every Present compare each hooked slot's live entry with the functions already hooked; a new one is hooked with a thunk
// that runs our normal detour, whose original is the FIRST function's trampoline (past our jmp, so never re-entered). While protection
// is on the thunk holds the device lock (ID3D11Multithread::Enter = the same critical section the protected variant takes).
// v5 (2026-12-11, ported from AKN CTXTWIN2 + MKR-11h):
//  - The swapped-in functions are SHARED by every protected context in the process (the headset runtime's or a helper's own device),
//    not only the game's. v4 sent all of them into our detours and then on to the GAME's plain function (skipping their lock).
//    AKN 11-30: other threads rewrote the marker plan mid-HUD = every marker broke (JJ). Now each new function gets its OWN thunk
//    and its OWN trampoline; mode 2 (default) lets only the game's context (its table address) into the detour, others go straight
//    to their own function. Live switch: command `ctxtwin 0|1|2` (0 = swapped-in functions straight through = no guard,
//    1 = every context through the detour = v4, 2 = game only).
//  - It must never fail silently: AKN logged "could NOT be hooked" every launch for 11 days (a data address passed as the detour)
//    while the HUD bug it guards against came back. Failures and "switched but no game call caught" are counted, raised by the
//    setup check (panel status + ===== line) and shown in every HEALTH line (status_line()).
#include <d3d11_4.h>
#include <MinHook.h>
#include <atomic>
#include <utility>
#include <cstdio>
#include <windows.h>
#include "core/util/log.h"

namespace bvr::gfx::ctxtwin {
constexpr int kMaxFns = 8;   // functions per slot: [0] = the first (plain) one with our normal hook, [1..] = swapped-in ones
struct Reg { int slot = 0; const char* name = ""; void* thunks[kMaxFns]{}; void** origs[kMaxFns]{}; void* known[kMaxFns]{}; int n = 0; };
struct State {
    Reg regs[32]; int nRegs = 0; ID3D11Multithread* mt = nullptr; void** vt = nullptr; bool mtTried = false;
    std::atomic<int> mode{2};
    std::atomic<unsigned> switches{0}, hooked{0}, failed{0};
    std::atomic<unsigned long long> gameCalls{0}, otherCalls{0};
    std::atomic<ULONGLONG> firstSwitchMs{0};
    std::atomic<void*> firstOther{nullptr};
};
inline State& state() { static State s; return s; }
// STRAIGHT (legoswvr 2026-12-25): while one of our own steps uses the game's context inside its own state object (SwapDeviceContextState), the switched-in
// functions are the only right ones: sending them on to the FIRST function lost whole draws / dispatches (newer DLSS models black, the panel empty). A step
// that holds a Straight goes to each switched-in function's own trampoline.
inline thread_local int t_straight = 0;
struct Straight { Straight() { ++t_straight; } ~Straight() { --t_straight; } Straight(const Straight&) = delete; Straight& operator=(const Straight&) = delete; };

template <auto D, int K> struct Thunk;
template <typename R, typename C, typename... A, R(STDMETHODCALLTYPE* D)(C, A...), int K> struct Thunk<D, K> {
    static inline void* orig = nullptr;   // this swapped-in function's own trampoline
    static R STDMETHODCALLTYPE call(C c, A... a) {
        State& s = state();
        const bool game = s.vt && c && *reinterpret_cast<void***>(c) == s.vt;   // the game's immediate context (table inside it)
        if (game) s.gameCalls.fetch_add(1, std::memory_order_relaxed);
        else { s.otherCalls.fetch_add(1, std::memory_order_relaxed); void* e = nullptr; s.firstOther.compare_exchange_strong(e, (void*)c); }
        const int mode = s.mode.load(std::memory_order_relaxed);
        if (orig && (t_straight || mode == 0 || (mode == 2 && !game)))
            return reinterpret_cast<R(STDMETHODCALLTYPE*)(C, A...)>(orig)(c, a...);
        ID3D11Multithread* m = s.mt; if (m && !m->GetMultithreadProtected()) m = nullptr;
        struct Lock { ID3D11Multithread* m; explicit Lock(ID3D11Multithread* p) : m(p) { if (m) m->Enter(); } ~Lock() { if (m) m->Leave(); } } lock(m);
        return D(c, a...);
    }
};
template <auto D, int... K> inline void fill(Reg& r, std::integer_sequence<int, K...>) {
    ((r.thunks[K] = reinterpret_cast<void*>(&Thunk<D, K>::call), r.origs[K] = &Thunk<D, K>::orig), ...);
}
// The immediate context the hooks were made on (its function table lives inside it, so the table address is fixed).
inline void set_table(void** vt) { state().vt = vt; }
inline void set_mode(int m) { state().mode.store(m < 0 ? 0 : (m > 2 ? 2 : m)); }
inline int mode() { return state().mode.load(); }
// Register a slot right after its first (normal) hook on `hooked`; later functions of the slot get Thunk<D, k>.
template <auto D> inline void track(int slot, void* hooked, const char* name) {
    State& s = state();
    for (int i = 0; i < s.nRegs; ++i) if (s.regs[i].slot == slot) return;
    if (s.nRegs >= 32) return;
    Reg& r = s.regs[s.nRegs++]; r.slot = slot; r.name = name; r.known[0] = hooked; r.n = 1;
    fill<D>(r, std::make_integer_sequence<int, kMaxFns>{});
}
// Called from Present AND from inside the OMSetRenderTargets detour (many times a frame, on the thread using the context): AKN showed
// swaps lasting ONE frame (TW1), which a once-per-Present check can miss. Cheap: one compare per registered slot, only for the
// immediate context the hooks were made on.
inline void poll(ID3D11DeviceContext* ctx) {
    State& s = state();
    if (!ctx || !s.nRegs) return;
    void** vt = *reinterpret_cast<void***>(ctx);
    if (s.vt && vt != s.vt) return;   // another context (deferred, a runtime's own device)
    int nNew = 0; char line[480]; int ln = 0;
    for (int i = 0; i < s.nRegs; ++i) {
        Reg& r = s.regs[i]; void* live = vt[r.slot];
        bool seen = false; for (int k = 0; k < r.n; ++k) seen |= r.known[k] == live;
        if (seen || r.n >= kMaxFns) continue;
        const int k = r.n;
        r.known[r.n++] = live;
        ULONGLONG z = 0; s.firstSwitchMs.compare_exchange_strong(z, GetTickCount64());
        if (!s.mt && !s.mtTried) {   // the device lock: ID3D11Multithread from the context, else the device; log why if neither
            s.mtTried = true;
            const HRESULT h1 = ctx->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&s.mt)); if (FAILED(h1)) s.mt = nullptr;
            HRESULT h2 = S_FALSE;
            if (!s.mt) { ID3D11Device* dev = nullptr; ctx->GetDevice(&dev); if (dev) { h2 = dev->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&s.mt)); if (FAILED(h2)) s.mt = nullptr; dev->Release(); } }
            BVR_LOG("[gfx] CTXTWIN device lock: %s (context QI %08lX, device QI %08lX)", s.mt ? "found" : "NOT available - thunks run without it", (unsigned long)h1, (unsigned long)h2);
        }
        MH_STATUS st = MH_CreateHook(live, r.thunks[k], r.origs[k]);   // the thunk FUNCTION k + its own trampoline (AKN MKR-11h)
        if (st == MH_OK) st = MH_QueueEnableHook(live);   // HOOKBATCH: one MH_ApplyQueued below (each enable freezes every thread)
        if (st != MH_OK) {
            s.failed.fetch_add(1);
            BVR_LOG("===== CTXTWIN slot %d %s: the context now calls %p - could NOT be hooked: %s - HUD/marker draws will escape our hooks =====",
                    r.slot, r.name, live, MH_StatusToString(st));
            continue;
        }
        ++nNew; if (ln < 440) ln += snprintf(line + ln, sizeof line - ln, " %d@%p", r.slot, live);
    }
    if (!nNew) return;
    const MH_STATUS ap = MH_ApplyQueued();
    if (ap == MH_OK) s.hooked.fetch_add(nNew); else s.failed.fetch_add(nNew);
    s.switches.fetch_add(1);
    BVR_LOG("[gfx] CTXTWIN d3d11 switched %d hooked context slots (protection %d, mode %d) - %s:%s", nNew, s.mt ? int(s.mt->GetMultithreadProtected()) : -1,
            s.mode.load(), ap == MH_OK ? "hooked with own thunks" : MH_StatusToString(ap), line);
}
// One line for HEALTH / the `ctxtwin` command.
inline int status_line(char* out, size_t n) {
    State& s = state();
    return snprintf(out, n, "ctxtwin mode %d: %u switches, %u functions hooked, %u FAILED; calls caught game %llu, other contexts %llu (first other %p)",
                    s.mode.load(), s.switches.load(), s.hooked.load(), s.failed.load(), s.gameCalls.load(), s.otherCalls.load(), s.firstOther.load());
}
// For the setup check: a problem text when the guard is broken, else nullptr.
//  - any swapped-in function could not be hooked;
//  - functions were hooked >= 10 s ago, the mode lets the game through the thunks, and not one game call was caught.
inline const char* problem() {
    State& s = state();
    if (s.failed.load()) return "CTXTWIN could NOT hook d3d11's switched drawing functions (HUD/marker draws escape the hooks)";
    const ULONGLONG t = s.firstSwitchMs.load();
    if (s.hooked.load() && s.mode.load() != 0 && t && GetTickCount64() - t > 10000 && !s.gameCalls.load())
        return "CTXTWIN hooked d3d11's switched drawing functions but caught NO game call (the guard is not working)";
    return nullptr;
}
}  // namespace bvr::gfx::ctxtwin
