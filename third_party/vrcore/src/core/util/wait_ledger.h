#pragma once
// vrcore WAIT LEDGER (from ACBVR perf P1/P2, 2026-11-20): time the game's CPU spends waiting for the GPU in calls we
// wrap (occlusion / event query reads, read-backs, our own drains). Off = one relaxed load per call. A game can
// forward every booking into its own perf report with set_sink (ACBVR: perf::wait). Playbook 19 "three ledgers".
namespace bvr::waits {
enum Kind { kOccGetData, kEventGetData, kRtData, kJobWait, kDrainColour, kDrainDepth, kDlssWait, kCount };
double now_ms();
bool on();
void set_on(bool enabled);
void wait(int kind, double ms, bool notReady);   // any thread
using Sink = void (*)(int kind, double ms, bool notReady);
void set_sink(Sink sink);
// Totals since the last call (and reset): ms and call counts per kind.
void take(double ms[kCount], unsigned calls[kCount]);
} // namespace bvr::waits
