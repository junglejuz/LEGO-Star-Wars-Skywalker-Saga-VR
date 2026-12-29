#include "core/util/wait_ledger.h"
#include <windows.h>
#include <atomic>
namespace bvr::waits {
namespace {
std::atomic<bool> g_on{false};
std::atomic<Sink> g_sink{nullptr};
std::atomic<long long> g_us[kCount]{};
std::atomic<unsigned> g_calls[kCount]{};
double qpc_ms() {
    static const double inv = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return 1000.0 / double(f.QuadPart); }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c); return double(c.QuadPart) * inv;
}
} // namespace
double now_ms() { return qpc_ms(); }
bool on() { return g_on.load(std::memory_order_relaxed); }
void set_on(bool enabled) { g_on.store(enabled, std::memory_order_relaxed); }
void set_sink(Sink sink) { g_sink.store(sink); }
void wait(int kind, double ms, bool notReady) {
    if (kind < 0 || kind >= kCount) return;
    g_us[kind].fetch_add(static_cast<long long>(ms * 1000.0), std::memory_order_relaxed);
    g_calls[kind].fetch_add(1, std::memory_order_relaxed);
    if (const Sink s = g_sink.load(std::memory_order_relaxed)) s(kind, ms, notReady);
}
void take(double ms[kCount], unsigned calls[kCount]) {
    for (int k = 0; k < kCount; ++k) {
        ms[k] = double(g_us[k].exchange(0)) / 1000.0;
        calls[k] = g_calls[k].exchange(0);
    }
}
} // namespace bvr::waits
