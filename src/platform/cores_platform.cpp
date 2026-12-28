// SPDX-License-Identifier: GPL-2.0-only
// Platform CPU affinity helpers:
// - Windows: round-robin affinity across logical cores (skipping core 0 for OS/UI when >= 4 cores)
//   so 4 simultaneous USB+DSP+HDZero pipelines spread evenly instead of colliding on one core.
// - macOS / other non-Linux: handled by OS scheduler / QoS classes.
#include "cores.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <algorithm>
#endif

namespace kp {

#ifdef _WIN32
namespace {
std::atomic<unsigned> g_rr_core{0};

int total_cores() {
  DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
  if (n == 0) {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    n = si.dwNumberOfProcessors;
  }
  return static_cast<int>(std::min<DWORD>(n, 64));
}
}  // namespace

int fastest_core(bool *alone) {
  const int n = total_cores();
  if (alone) *alone = (n >= 4);
  if (n <= 1) return -1;
  // Reserve core 0 for UI/OS interrupts when we have plenty of cores.
  const int start = (n >= 4) ? 1 : 0;
  const int pool = n - start;
  const unsigned idx = g_rr_core.fetch_add(1, std::memory_order_relaxed);
  return start + static_cast<int>(idx % static_cast<unsigned>(pool));
}

bool keep_on_core(int core) {
  const int n = total_cores();
  if (core < 0 || core >= n || core >= 64) return false;
  const DWORD_PTR mask = (static_cast<DWORD_PTR>(1) << core);
  const DWORD_PTR prev = SetThreadAffinityMask(GetCurrentThread(), mask);
  if (prev == 0) return false;
  return prev != mask;
}

void any_core() {
  const int n = total_cores();
  if (n <= 0) return;
  const DWORD_PTR mask = (n >= 64) ? ~static_cast<DWORD_PTR>(0) : ((static_cast<DWORD_PTR>(1) << n) - 1);
  SetThreadAffinityMask(GetCurrentThread(), mask);
}
#else
int fastest_core(bool *alone) {
  if (alone) *alone = false;
  return -1;
}

bool keep_on_core(int) { return false; }

void any_core() {}
#endif

}  // namespace kp
