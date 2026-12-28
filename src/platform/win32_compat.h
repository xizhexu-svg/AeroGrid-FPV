// SPDX-License-Identifier: GPL-2.0-only
// Windows (MSVC / clang-cl / clang-msvc / MinGW) compatibility shim for kepyur's POSIX calls in radio.cpp.
#pragma once
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <ctime>

#ifndef PRIO_PROCESS
#define PRIO_PROCESS 0
#endif

#ifndef CLOCK_THREAD_CPUTIME_ID
#define CLOCK_THREAD_CPUTIME_ID 3
#endif

static inline int gettid() {
  return static_cast<int>(GetCurrentThreadId());
}

static inline int setpriority(int, int, int nice) {
  // Map POSIX nice values to Windows thread priority classes:
  // USB capture thread uses -19 (time critical / highest); DSP threads use -10 (above normal / highest).
  int prio = THREAD_PRIORITY_NORMAL;
  if (nice <= -15) {
    prio = THREAD_PRIORITY_TIME_CRITICAL;
    using AvSetFn = HANDLE(WINAPI *)(LPCWSTR, LPDWORD);
    static HMODULE avrt = LoadLibraryW(L"avrt.dll");
    static AvSetFn av_set = avrt ? reinterpret_cast<AvSetFn>(GetProcAddress(avrt, "AvSetMmThreadCharacteristicsW")) : nullptr;
    thread_local HANDLE mmcss_h = nullptr;
    if (!mmcss_h && av_set) {
      DWORD idx = 0;
      mmcss_h = av_set(L"Pro Audio", &idx);
    }
  } else if (nice <= -5) {
    prio = THREAD_PRIORITY_HIGHEST;
  } else if (nice < 0) {
    prio = THREAD_PRIORITY_ABOVE_NORMAL;
  }
  return SetThreadPriority(GetCurrentThread(), prio) ? 0 : -1;
}

#if defined(_MSC_VER) && !defined(__MINGW32__)
static inline int fpv_win32_clock_gettime(int clk_id, struct timespec *ts) {
  if (!ts) return -1;
  if (clk_id == CLOCK_THREAD_CPUTIME_ID) {
    FILETIME creation{}, exit_t{}, kernel{}, user{};
    if (!GetThreadTimes(GetCurrentThread(), &creation, &exit_t, &kernel, &user)) {
      ts->tv_sec = 0;
      ts->tv_nsec = 0;
      return -1;
    }
    const uint64_t k = (static_cast<uint64_t>(kernel.dwHighDateTime) << 32) | kernel.dwLowDateTime;
    const uint64_t u = (static_cast<uint64_t>(user.dwHighDateTime) << 32) | user.dwLowDateTime;
    const uint64_t total_100ns = k + u;
    ts->tv_sec = static_cast<time_t>(total_100ns / 10000000ull);
    ts->tv_nsec = static_cast<long>((total_100ns % 10000000ull) * 100ull);
    return 0;
  }
  ts->tv_sec = 0;
  ts->tv_nsec = 0;
  return -1;
}
#ifndef clock_gettime
#define clock_gettime fpv_win32_clock_gettime
#endif
#endif

#endif
