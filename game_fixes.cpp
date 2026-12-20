// Naruto Shippuden: Ultimate Ninja Storm 3 Full Burst: game-specific host code.
//
// Every address belongs to the default.xex pinned in disc-manifest.json.

#include "nuns3_pch.h"

#include <sched.h>
#include <time.h>

#include <chrono>
#include <mutex>
#include <unordered_set>

// The XDK Direct3D library waits for the GPU (ring buffer space, fences) in loops that call
// sub_82745670 with a wait record (+0 device, +8 last fence seen, +12 tick count at that time). It
// pauses with 32 db16cyc instructions, checks for a GPU hang, and returns 1 to keep waiting. The pause
// translates to nothing, so a waiting thread would spin a whole core. A check that says "keep waiting"
// yields during the first millisecond of a wait, so short waits end as soon as the GPU catches up, and
// sleeps 0.1 ms at a time after that. Checks of one wait follow each other at once, so a pause of more
// than 2 ms since the last one starts a new wait.
REX_EXTERN(__imp__sub_82745670);
REX_HOOK_RAW(sub_82745670) {
  using Clock = std::chrono::steady_clock;
  thread_local u32 wait_record = 0;
  thread_local Clock::time_point wait_started, last_check;
  const u32 record = ctx.r3.u32;
  __imp__sub_82745670(ctx, base);
  if (ctx.r3.u32 == 0) {
    return;
  }
  const auto now = Clock::now();
  if (record != wait_record || now - last_check > std::chrono::milliseconds(2)) {
    wait_record = record;
    wait_started = now;
  }
  if (now - wait_started < std::chrono::milliseconds(1)) {
    sched_yield();
  } else {
    const timespec pause = {0, 100000};
    nanosleep(&pause, nullptr);
  }
  last_check = Clock::now();
}

namespace nuns3 {
void ResetGameFixes();
}

// Thread names. The game names threads from outside (sub_828D4DA8, the SetThreadName exception
// through RaiseException, sub_828BD368). In the runtime a new thread stores its own first name before
// it enters guest code; when both happen at the same moment, the same string is freed twice and the
// app aborts (seen in other ports). Names only serve debuggers, so one that arrives before the thread
// has reached its XAPI entry (sub_828BD470) is dropped. Thread numbers are not used twice in one start.
namespace {
std::mutex g_thread_lock;
std::unordered_set<u32> g_started_threads;
}  // namespace

REX_EXTERN(__imp__sub_828BD470);
REX_HOOK_RAW(sub_828BD470) {
  const u32 thread = REX_LOAD_U32(ctx.r13.u32 + 256);
  {
    std::lock_guard guard(g_thread_lock);
    g_started_threads.insert(REX_LOAD_U32(thread + 332));
  }
  __imp__sub_828BD470(ctx, base);
}

REX_EXTERN(__imp__sub_828BD368);
REX_HOOK_RAW(sub_828BD368) {
  constexpr u32 kSetThreadName = 0x406D1388;
  if (ctx.r3.u32 == kSetThreadName && ctx.r5.u32 == 4 && ctx.r6.u32 != 0 &&
      REX_LOAD_U32(ctx.r6.u32) == 0x1000) {
    const u32 target = REX_LOAD_U32(ctx.r6.u32 + 8);
    if (target != ~u32{0}) {
      std::lock_guard guard(g_thread_lock);
      if (!g_started_threads.contains(target)) {
        return;
      }
    }
  }
  __imp__sub_828BD368(ctx, base);
}

// Thread numbers begin again when the game is started a second time in one process (Xenith).
void nuns3::ResetGameFixes() {
  std::lock_guard guard(g_thread_lock);
  g_started_threads.clear();
}
